#pragma once
#include "core/playback/aligned_player.hpp"
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>

namespace desktop::analysisOutput {

// This rejects invalid top-level callback metadata before any buffer access.
// The table and non-null channel spans are still supplied by JUCE: their
// allocation and length cannot be authenticated from this callback signature.
[[nodiscard]] constexpr bool validCallbackMetadata(const void* outputTable,
                                                   int inputs,int outputs,int frames) noexcept {
    return outputTable!=nullptr && inputs>=0 && outputs>=0 && frames>=0;
}

// Confined to the single Windows Analysis WASAPI output owner. A receipt
// proves that a full application output block was silent for an exact
// explicit Pause/Stop command. It is NOT endpoint release or WASAPI drain.
struct QuiescenceReceipt {
    std::uint64_t lease;
    std::uint64_t pause;
    constexpr bool operator==(const QuiescenceReceipt&) const = default;
};

class OwnedPreview final {
    using Word=std::uint64_t;
    enum class Phase : Word { none, opening, startSeen, idle, changing, playing, paused };
    static constexpr Word shift=4, phaseMask=7, faultBit=8;
    static constexpr std::size_t maximumProofFrames=32768;
    static_assert(std::atomic<Word>::is_always_lock_free,
                  "Analysis quiescence must not add a callback mutex");
    static_assert(std::atomic<const void*>::is_always_lock_free);
    static constexpr Word stamp(Word revision,Phase phase) noexcept {
        return (revision<<shift)|static_cast<Word>(phase);
    }
    static constexpr Word revisionOf(Word value) noexcept { return value>>shift; }
    static constexpr bool is(Word value,Phase phase) noexcept {
        return (value & (phaseMask|faultBit))==static_cast<Word>(phase);
    }
    static constexpr Word withPhase(Word value,Phase phase) noexcept {
        return stamp(revisionOf(value),phase);
    }

public:
    // Workbench gets only this capability, with its unchanged player syntax.
    // It cannot mint a lease, submit a native callback, or read an unowned
    // player reference. Only Output owns the binding and rendering methods.
    class Controls final {
    public:
        Controls(const Controls&)=delete;
        Controls& operator=(const Controls&)=delete;
        bool select(std::size_t lane) noexcept { return owner_.audio_.select(lane); }
        bool seek(std::size_t frame) noexcept { return owner_.audio_.seek(frame); }
        void setPlaying(bool play) noexcept { owner_.setPlaying(play); }
        bool isPlaying() const noexcept { return owner_.audio_.isPlaying(); }
        std::size_t position() const noexcept { return owner_.audio_.position(); }
        void setLooping(bool loop) noexcept { owner_.audio_.setLooping(loop); }
        void setGain(float scalar) noexcept { owner_.audio_.setGain(scalar); }
    private:
        friend class OwnedPreview;
        explicit Controls(OwnedPreview& owner) noexcept :owner_(owner) {}
        OwnedPreview& owner_;
    };
    Controls controls() noexcept { return Controls(*this); }

    // Bind, retire, prepare and explicit Controls commands run on the one
    // existing UI owner. Native fault/ready/ack observations may arrive from
    // other threads. Never reopen, stop, or reconfigure audio in this class.
    void begin(const void* exactDevice,unsigned expectedChannels) noexcept {
        retire();
        if (!exactDevice || expectedChannels==0 || expectedChannels>2) return;
        const auto next=nextRevision();
        if (!next) return;
        lease_.store(next);
        channels_.store(expectedChannels);
        endpoint_.store(exactDevice);
        state_.store(stamp(next,Phase::opening));
    }
    void retire() noexcept {
        state_.store(0);
        endpoint_.store(nullptr);
        lease_.store(0);
        channels_.store(0);
    }
    bool prepare(const voxgleam::playback::Clip* tracks,std::size_t count,unsigned rate) noexcept {
        return audio_.prepare(tracks,count,rate);
    }
    void aboutToStart(const void* observedDevice,bool healthyOutputOnly,unsigned activeChannels) noexcept {
        auto current=state_.load();
        if (!observedDevice || observedDevice!=endpoint_.load() || !healthyOutputOnly ||
            activeChannels!=channels_.load() || !is(current,Phase::opening) ||
            !state_.compare_exchange_strong(current,withPhase(current,Phase::startSeen))) fault();
    }
    void didStart(const void* actualDevice) noexcept {
        auto current=state_.load();
        if (!actualDevice || actualDevice!=endpoint_.load() || !is(current,Phase::startSeen) ||
            !state_.compare_exchange_strong(current,withPhase(current,Phase::idle))) fault();
    }
    void fault() noexcept { state_.fetch_or(faultBit); }

    // Exactly the existing WASAPI backend's one serial block producer enters
    // here. Its old audio rendering is untouched; only the first qualifying
    // Pause block is scanned. Invalid buffers can never furnish a receipt.
    void render(float* const* out,std::size_t channels,std::size_t frames) noexcept {
        const auto before=state_.load();
        if (!out || channels==0 || frames==0) { fault(); audio_.render(out,channels,frames); return; }
        const bool bound=is(before,Phase::startSeen) || is(before,Phase::idle) ||
            is(before,Phase::playing) || is(before,Phase::changing) || is(before,Phase::paused);
        bool validShape=bound && channels==channels_.load() && frames<=maximumProofFrames;
        if (validShape) {
            for (std::size_t c=0;c<channels;++c) validShape=validShape && out[c]!=nullptr;
        }
        if (bound && !validShape) fault();
        const bool mayAcknowledge=is(before,Phase::paused) && validShape &&
            acknowledged_.load()!=before && !audio_.isPlaying();
        audio_.render(out,channels,frames);
        if (mayAcknowledge) completePausedBlock(before,out,channels,frames,[]() noexcept {});
    }

    // Re-observe at each use; a previously returned value is not authority.
    [[nodiscard]] std::optional<QuiescenceReceipt> receipt() const noexcept {
        const auto before=state_.load();
        if (!is(before,Phase::paused) || acknowledged_.load()!=before || audio_.isPlaying()) return {};
        const auto lease=lease_.load();
        if (!lease || state_.load()!=before) return {};
        return QuiescenceReceipt{lease,revisionOf(before)};
    }
private:
#if defined(VOXGLEAM_ANALYSIS_QUIESCENCE_TEST)
    friend struct QuiescenceFixture;
#endif
    template<class BeforeStore>
    void completePausedBlock(Word before,float* const* out,std::size_t channels,std::size_t frames,
                             BeforeStore beforeStore) noexcept {
        if (!is(before,Phase::paused) || state_.load()!=before || audio_.isPlaying()) return;
        for (std::size_t c=0;c<channels;++c)
            for (std::size_t i=0;i<frames;++i)
                if (out[c][i]!=0.f) { fault(); return; }
        if (state_.load()==before) {
            // Production is an empty inline call. The unit test can stop
            // after this final read to force an actual late stale store.
            beforeStore();
            acknowledged_.store(before);
        }
    }
    Word nextRevision() noexcept {
        constexpr auto max=(std::numeric_limits<Word>::max)()>>shift;
        if (revision_==max) { fault(); return 0; }
        return ++revision_;
    }
    void setPlaying(bool play) noexcept {
        auto old=state_.load();
        // Invalid or starting routes behave as before but grant no witness.
        if (!(is(old,Phase::idle) || is(old,Phase::playing) || is(old,Phase::paused))) {
            audio_.setPlaying(play); return;
        }
        const auto serial=nextRevision();
        const auto change=stamp(serial,Phase::changing);
        if (!serial || !state_.compare_exchange_strong(old,change)) {
            audio_.setPlaying(play); return;
        }
        const bool explicitPause=!play &&
            (is(old,Phase::paused) || (is(old,Phase::playing) && audio_.isPlaying()));
        audio_.setPlaying(play);
        auto expected=change;
        // If loss arrives during this command, the CAS cannot clear it.
        (void)state_.compare_exchange_strong(expected,stamp(serial,play?Phase::playing:
                    explicitPause?Phase::paused:Phase::idle));
    }

    voxgleam::playback::AlignedPlayer audio_;
    Word revision_{}; // only the control owner increments; never wraps
    std::atomic<Word> state_{},lease_{},acknowledged_{},channels_{};
    std::atomic<const void*> endpoint_{};
};

} // namespace desktop::analysisOutput
