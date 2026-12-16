#pragma once
#include "core/rack/backing_preview.hpp"
#include "core/rack/stream_session.hpp"
#include <atomic>
#include <memory>

namespace voxgleam::rack {

// Preview keeps envelopes only. Load the same local WAV revision on a worker,
// never from the render thread. Mono becomes explicit L/R in prepareBacking.
struct PreparedRackBacking {
    app::SourceRevision revision;
    BackingAudio audio;
};
[[nodiscard]] inline std::optional<PreparedRackBacking> loadPreviewPcm(
        const BackingPreview& selected,unsigned deviceRate,std::stop_token stop={}) {
    namespace dd=app::detail;
    dd::checkpoint(stop);
#ifdef _WIN32
    if (selected.source.native().starts_with(L"\\\\"))
        throw dd::Invalid("select a WAV on a local drive");
#endif
    auto ext=selected.source.extension().string();
    for (auto& c:ext) if (c>='A' && c<='Z') c=static_cast<char>(c+('a'-'A'));
    if (ext!=".wav" || (deviceRate!=44100 && deviceRate!=48000)) return {};
    dd::WavSource wav(selected.source,stop);
    const auto& info=wav.info;
    if (info.revision!=selected.info.revision || !info.totalFrames ||
        info.totalFrames>300ULL*info.sampleRate || info.totalFrames>backingLimitFrames) return {};
    std::vector<float> left,right;
    left.reserve(static_cast<std::size_t>(info.totalFrames));
    if (info.channels==2) right.reserve(static_cast<std::size_t>(info.totalFrames));
    for (std::uint64_t at=0;at<info.totalFrames;at+=8192) {
        dd::checkpoint(stop);
        const auto frames=std::min<std::uint64_t>(8192,info.totalFrames-at);
        const auto l=wav.decode({at,frames},stop,0u);
        left.insert(left.end(),l.samples.begin(),l.samples.end());
        if (info.channels==2) {
            const auto r=wav.decode({at,frames},stop,1u);
            right.insert(right.end(),r.samples.begin(),r.samples.end());
        }
    }
    wav.checkRevision();
    auto pcm=prepareBacking(left,right,info.sampleRate,deviceRate,stop);
    dd::checkpoint(stop);
    wav.checkRevision();
    if (!pcm) return {};
    return PreparedRackBacking{info.revision,std::move(*pcm)};
}

// Issued/retained only by the trusted existing device owner, after that exact
// StreamSession is live and software output was separately approved. Never
// synthesize this from a UI ordinal, inventory match or selected file alone.
struct ConfirmedRackOutput {
    Id ticket{};
    DeviceRoute route{};
    friend bool operator==(const ConfirmedRackOutput&,const ConfirmedRackOutput&)=default;
};
struct BackingPosition {
    std::size_t frame{};
    bool callbackPlaying{},stopPending{},retiring{};
};

// One lane per existing output registration. Backend owner calls cold/control
// methods; the same single render thread as StreamSession calls process().
// No OS/audio-device methods, disk or locks on the render path. Keep the lane
// with its native callback context even if stop fails. Stop will not imply a
// release of the OS route, which remains the parent's native close contract.
class RackBackingPlayback final {
    struct Asset {
        Id generation{};
        BackingAudio pcm;
    };
    enum class Action : std::uint8_t { play, seek, range };
    struct Command {
        Id generation{},fence{};
        Action action{};
        std::size_t start{},end{};
        bool loop{};
    };
    static_assert(std::atomic<Id>::is_always_lock_free);
    static_assert(std::atomic<unsigned>::is_always_lock_free);
    static_assert(std::atomic<bool>::is_always_lock_free);
    static_assert(std::atomic<const Asset*>::is_always_lock_free);
    static constexpr unsigned slots=16;
public:
    RackBackingPlayback(StreamSession& session,ConfirmedRackOutput out) noexcept
        :session_(session),output_(out) {}
    RackBackingPlayback(const RackBackingPlayback&)=delete;
    RackBackingPlayback& operator=(const RackBackingPlayback&)=delete;

    // Takes ownership on success only. Commit must match the current preview
    // revision/selection on the UI owner before calling here. A successful
    // mount is always stopped, with no implicit endpoint open or playback.
    [[nodiscard]] bool mount(ConfirmedRackOutput out,PreparedRackBacking& staged) {
        (void)collectRetired();
        if (!activeFor(out) || owned_ || nextGeneration_==std::numeric_limits<Id>::max() ||
            staged.audio.rate!=out.route.rate || staged.audio.left.empty() ||
            staged.audio.left.size()>backingLimitFrames || staged.audio.left.size()!=staged.audio.right.size())
            return false;
        // Allocate holder before consuming caller's PCM.
        auto next=std::make_unique<Asset>();
        next->generation=++nextGeneration_;
        next->pcm=std::move(staged.audio);
        owned_=std::move(next);
        // Do not expose the previous source position during new asset attach.
        published_.store(0,std::memory_order_relaxed);
        wanted_.store(owned_.get(),std::memory_order_release);
        return true;
    }
    [[nodiscard]] bool play(ConfirmedRackOutput out) noexcept {
        return queue(out,{0,0,Action::play});
    }
    // A jump or loop-range edit stops. This avoids resuming across the edit
    // or across a source switch. Explicit Play required again.
    [[nodiscard]] bool seek(ConfirmedRackOutput out,std::size_t frame) noexcept {
        if (!owned_ || frame>=owned_->pcm.left.size()) return false;
        return queue(out,{0,0,Action::seek,frame});
    }
    [[nodiscard]] bool loop(ConfirmedRackOutput out,std::size_t first,std::size_t end,bool enabled) noexcept {
        if (!owned_ || first>=end || end>owned_->pcm.left.size()) return false;
        return queue(out,{0,0,Action::range,first,end,enabled});
    }
    void stop(ConfirmedRackOutput out) noexcept {
        if (matches(out)) invalidateCommands();
    }
    // An accepted file change first stops the old lane; a cancelled chooser
    // should not call this. Caller may attach replacement only after the
    // old cache has really been detached. No refcount/free on audio thread.
    void unmount(ConfirmedRackOutput out) noexcept {
        if (!matches(out)) return;
        invalidateCommands();
        if (owned_ && !detaching_) {
            detaching_=true;
            wanted_.store(nullptr,std::memory_order_release);
            retireRequest_.store(owned_->generation,std::memory_order_release);
        }
    }
    [[nodiscard]] bool collectRetired() noexcept {
        if (!detaching_ || !owned_ || retireReceipt_.load(std::memory_order_acquire)!=owned_->generation)
            return false;
        owned_.reset();
        detaching_=false;
        return true;
    }
    // Thread-safe late event fence; must be called only with this exact
    // registration. Also revoke native output in StreamSession on loss.
    void revoke(ConfirmedRackOutput out) noexcept {
        if (matches(out)) revoked_.store(true,std::memory_order_release);
    }
    // Owner only, AFTER real native positive close and session.closed().
    // Unknown or failed stop preserves the lane and its PCM, disarmed.
    [[nodiscard]] bool closed(ConfirmedRackOutput out,CloseReceipt receipt) noexcept {
        if (!matches(out) || receipt!=CloseReceipt::closedAndDrained || session_.state()!=StreamState::idle)
            return false;
        revoke(out);
        transport_.detach(); // native callback already drained; safe on owner
        mounted_=nullptr;
        wanted_.store(nullptr,std::memory_order_relaxed);
        owned_.reset();
        detaching_=false;
        published_.store(0,std::memory_order_relaxed);
        stopReceipt_.store(stopFence_.load(std::memory_order_relaxed),std::memory_order_release);
        return true;
    }
    // Owner-only display snapshot. Position is in the current device rate,
    // not source-file samples; command accepted does not mean audio heard.
    [[nodiscard]] BackingPosition position() const noexcept {
        const auto ack=stopReceipt_.load(std::memory_order_acquire);
        const bool stopping=stopFence_.load(std::memory_order_acquire)!=ack;
        const auto p=published_.load(std::memory_order_acquire);
        return {static_cast<std::size_t>(p>>1),
                !stopping && (p&1) && !revoked_.load(std::memory_order_acquire) &&
                    session_.state()==StreamState::live,
                stopping,detaching_};
    }

    // Call from the confirmed native renderer in place of its existing
    // session.process() line, after its normal identity/format/clock checks.
    // Session still owns precisely the same native output and microphone
    // controls; a backing transport command cannot arm either one.
    Result process(ConfirmedRackOutput observed,std::span<const float* const> capture,
                    std::span<float* const> playback,unsigned frames) noexcept {
        // A different callback context must drop, never touch arbitrary
        // output memory or revoke the current session from a delayed token.
        if (!matches(observed)) return {Status::invalidBuffers,{}};
        const auto hush=[&]() {
            const bool silent=DeviceBlock::silenceIfSafe(capture,playback,frames);
            return Result{silent?Status::stopped:Status::invalidBuffers,{}};
        };
        if (revoked_.load(std::memory_order_acquire)) return hush();
        const auto beds=renderBacking(observed,frames);
        const auto result=session_.process(output_.ticket,capture,playback,frames,beds.left,beds.right);
        if (revoked_.load(std::memory_order_acquire)) return hush();
        if (result.status!=Status::ok) {
            // Do not continue advancing transport on a route that became
            // disarmed, muted or invalid at the DSP boundary. Do not resume
            // on the next period without another explicit Play.
            transport_.stop();
            observe(false);
            if (session_.state()!=StreamState::live) revoke(observed);
        }
        return result;
    }
private:
    struct Beds { std::span<const float> left{},right{}; };
    bool matches(ConfirmedRackOutput out) const noexcept {
        return out==output_ && out.ticket && out.route.group && out.route.capture && out.route.playback &&
            (out.route.rate==44100 || out.route.rate==48000) &&
            (out.route.frames==128 || out.route.frames==256);
    }
    bool activeFor(ConfirmedRackOutput out) const noexcept {
        return matches(out) && !revoked_.load(std::memory_order_acquire) && session_.state()==StreamState::live;
    }
    void invalidateCommands() noexcept {
        const auto old=stopFence_.load(std::memory_order_relaxed); // owner is sole writer
        if (old==std::numeric_limits<Id>::max()) revoke(output_);
        else stopFence_.store(old+1,std::memory_order_release);
    }
    bool queue(ConfirmedRackOutput out,Command c) noexcept {
        if (!activeFor(out) || !owned_ || detaching_) return false;
        c.generation=owned_->generation;
        c.fence=stopFence_.load(std::memory_order_relaxed);
        const auto write=write_.load(std::memory_order_relaxed);
        const auto next=(write+1)%slots;
        if (next==read_.load(std::memory_order_acquire)) return false;
        commands_[write]=c;
        write_.store(next,std::memory_order_release);
        return true;
    }
    void observe(bool playing) noexcept {
        const auto value=(static_cast<Id>(transport_.position())<<1)|static_cast<Id>(playing);
        published_.store(value,std::memory_order_release);
    }
    Beds renderBacking(ConfirmedRackOutput out,unsigned frames) noexcept {
        const auto retire=retireRequest_.load(std::memory_order_acquire);
        if (retire && retire!=retireReceipt_.load(std::memory_order_relaxed)) {
            transport_.detach();
            mounted_=nullptr;
            observe(false);
            retireReceipt_.store(retire,std::memory_order_release);
            return {}; // never touch that allocation after the receipt
        }
        const auto fence=stopFence_.load(std::memory_order_acquire);
        if (fence!=appliedFence_) {
            transport_.stop();
            observe(false);
            appliedFence_=fence;
            stopReceipt_.store(fence,std::memory_order_release);
        }
        if (!activeFor(out) || frames!=out.route.frames) { transport_.stop(); observe(false); return {}; }
        const auto* desired=wanted_.load(std::memory_order_acquire);
        if (desired!=mounted_) {
            transport_.detach();
            mounted_=desired;
            if (mounted_ && !transport_.attach(mounted_->pcm,out.route.rate)) {
                mounted_=nullptr;
                observe(false);
                return {};
            }
        }
        // Bound command processing to the queue present on block entry.
        auto read=read_.load(std::memory_order_relaxed);
        const auto end=write_.load(std::memory_order_acquire);
        while (read!=end) {
            const auto c=commands_[read];
            read=(read+1)%slots;
            if (!mounted_ || c.generation!=mounted_->generation || c.fence!=fence) continue;
            switch (c.action) {
                case Action::play:
                    if (!transport_.play()) { transport_.stop(); (void)transport_.play(); }
                    break;
                case Action::seek:
                    transport_.pause();
                    (void)transport_.seek(c.start);
                    break;
                case Action::range:
                    transport_.pause();
                    (void)transport_.range(c.start,c.end,c.loop);
                    break;
            }
        }
        read_.store(read,std::memory_order_release);
        if (!mounted_ || !transport_.playing()) { observe(false); return {}; }
        const auto left=std::span(left_).first(frames);
        const auto right=std::span(right_).first(frames);
        const auto block=transport_.produce(left,right);
        if (!block.ok || !activeFor(out) || stopFence_.load(std::memory_order_acquire)!=fence ||
            wanted_.load(std::memory_order_acquire)!=mounted_) {
            transport_.stop();
            observe(false);
            return {};
        }
        observe(transport_.playing());
        return {left,right};
    }

    StreamSession& session_;
    const ConfirmedRackOutput output_;
    std::unique_ptr<const Asset> owned_;
    bool detaching_{};
    Id nextGeneration_{};
    std::atomic<const Asset*> wanted_{};
    std::atomic<Id> retireRequest_{},retireReceipt_{},stopFence_{},stopReceipt_{},published_{};
    std::atomic<bool> revoked_{};
    std::atomic<unsigned> read_{},write_{};
    std::array<Command,slots> commands_{};
    const Asset* mounted_{};
    Id appliedFence_{};
    BackingTransport transport_;
    std::array<float,256> left_{},right_{};
};
}
