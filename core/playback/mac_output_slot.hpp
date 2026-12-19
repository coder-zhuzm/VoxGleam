#pragma once
#include <atomic>
#include <cstdint>
#include <limits>

namespace voxgleam::playback::mac_pair_output { class CallbackLease; }
namespace voxgleam::desktop::timeline_mac_output_slot { class Permit; }
namespace voxgleam::playback::mac_output {
class Lease;

// The optional paired native ABI distinguishes silence from a dropped block.
enum class SubmitBlock { audio, silence, drop };

// One process-local slot across Analysis, sealed Pair and opt-in Timeline
// AUHAL playback. This is not a capture/live-rack permission. Each caller
// must also hold its actual reviewed Workbench graph authority.
class ProcessOutputSlot final {
    friend class Lease;
    friend class voxgleam::playback::mac_pair_output::CallbackLease;
    friend class voxgleam::desktop::timeline_mac_output_slot::Permit;
    using Key=std::uintptr_t;
    static constexpr Key legacy=1;

    // The existing owners keep their prior private boolean API/protocol. A
    // legacy release cannot clear an exact newer Timeline capability.
    [[nodiscard]] static bool claim() noexcept {
        Key empty{};
        return holder_.compare_exchange_strong(empty,legacy,std::memory_order_acq_rel);
    }
    static void release() noexcept {
        auto old=legacy;
        (void)holder_.compare_exchange_strong(old,0,std::memory_order_acq_rel);
    }
    [[nodiscard]] static Key claimTimeline() noexcept {
        if(holder_.load(std::memory_order_acquire))return 0;
        auto prior=sequence_.load(std::memory_order_relaxed);
        while(prior!=std::numeric_limits<Key>::max()) {
            if(sequence_.compare_exchange_weak(prior,prior+1,std::memory_order_relaxed)) {
                Key empty{};
                return holder_.compare_exchange_strong(empty,prior+1,std::memory_order_acq_rel)?prior+1:0;
            }
        }
        return 0; // exhaustion never reuses a holder identity
    }
    [[nodiscard]] static bool currentTimeline(Key exact) noexcept {
        return exact>legacy && holder_.load(std::memory_order_acquire)==exact;
    }
    static void releaseTimeline(Key exact) noexcept {
        if(exact>legacy)(void)holder_.compare_exchange_strong(exact,0,std::memory_order_acq_rel);
    }
    inline static std::atomic<Key> holder_{};
    inline static std::atomic<Key> sequence_{legacy}; // identity source, NOT another occupancy flag
};
}
