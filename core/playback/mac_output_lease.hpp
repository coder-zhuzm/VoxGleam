#pragma once
#include "aligned_player.hpp"
#include "mac_output_slot.hpp"
#include "core/rack/mac_endpoint_registry.hpp"
#include <memory>
#include <thread>

namespace voxgleam::playback::mac_output {
using rack::mac_endpoints::Endpoint;
using rack::mac_endpoints::Side;
using rack::mac_endpoints::Snapshot;
using rack::mac_endpoints::Transport;

// A callback carries a never-reused number, not a pointer to the window,
// a file, a session or a player. A late device notification from an older
// unit cannot invalidate a newly selected output. UI has one owner thread.
class Lease final {
public:
    using Token=std::uintptr_t;
    static_assert(std::atomic<Token>::is_always_lock_free);
    static_assert(std::atomic<Lease*>::is_always_lock_free);
    Lease()=default;
    Lease(const Lease&)=delete;
    Lease& operator=(const Lease&)=delete;
    ~Lease() {
        if (!key_) return;
        // Native close failed. Leave the process slot quarantined and wait
        // only for a bounded player block that had entered before revocation.
        revoke(key_);
        while (rendering_.test()) std::this_thread::yield();
        current_.store(nullptr);
    }
    static bool supported(const Endpoint& endpoint) noexcept {
        return endpoint.object && !endpoint.uid.empty() && !endpoint.name.empty() &&
            endpoint.output.channels>=1 && endpoint.output.channels<=2 &&
            endpoint.rate && endpoint.transport!=Transport::aggregate &&
            endpoint.transport!=Transport::virtualDevice;
    }
    template<class Clips>
    Token prepare(const Endpoint& selected,const Snapshot& latest,std::shared_ptr<const Clips> owner) noexcept {
        if (key_ || !owner || !supported(selected) || !latest.retain(Side::output,&selected) ||
            owner->count<1 || owner->count>4 || owner->length<=0 ||
            (owner->rate!=44100 && owner->rate!=48000) ||
            !ProcessOutputSlot::claim()) return 0;
        if (next_==std::numeric_limits<Token>::max()) {
            ProcessOutputSlot::release();
            return 0;
        }
        std::array<Clip,4> sources{};
        for (int i=0;i<owner->count;++i)
            sources[static_cast<std::size_t>(i)]={owner->at(i),static_cast<std::size_t>(owner->length)};
        if (!player.prepare(sources.data(),static_cast<std::size_t>(owner->count),static_cast<unsigned>(owner->rate))) {
            ProcessOutputSlot::release(); return 0;
        }
        clips_=std::move(owner);
        channels_=selected.output.channels;
        key_=++next_;
        current_.store(this);
        active_.store(key_);
        return key_;
    }
    static void revoke(Token key) noexcept {
        if (key) active_.compare_exchange_strong(key,0);
    }
    static bool render(Token key,float* const* outputs,unsigned channels,unsigned frames) noexcept {
        if (!outputs || !channels || channels>2 || !frames || frames>32768 ||
            !outputs[0] || (channels==2 && !outputs[1])) { revoke(key); return false; }
        const auto silence=[&] {
            for (unsigned i=0;i<channels;++i) std::fill_n(outputs[i],frames,0.f);
            return false;
        };
        if (!key || active_.load()!=key) return silence();
        if (rendering_.test_and_set()) { revoke(key); return silence(); }
        bool written=false;
        if (active_.load()==key) {
            auto* owner=current_.load();
            if (!owner || owner->channels_!=channels) revoke(key);
            else {
                owner->player.render(outputs,channels,frames);
                written=active_.load()==key;
            }
        }
        rendering_.clear();
        return written || silence();
    }
    void stop() noexcept { revoke(key_); player.setPlaying(false); }
    // Called only after a positive native stop + disposal result. No claim
    // of hardware buffer drain or of audible silence at the physical device.
    bool retire() noexcept {
        if (!key_) return true;
        stop();
        if (rendering_.test()) return false;
        current_.store(nullptr);
        clips_.reset(); key_=0;
        ProcessOutputSlot::release();
        return true;
    }
    bool open() const noexcept { return key_!=0; }
    bool lost() const noexcept { return key_ && active_.load()!=key_; }
    AlignedPlayer player;
private:
    inline static std::atomic<Lease*> current_{};
    inline static std::atomic<Token> active_{};
    inline static std::atomic_flag rendering_{};
    inline static Token next_{};
    std::shared_ptr<const void> clips_;
    Token key_{};
    unsigned channels_{};
};
}
