#pragma once
#include <atomic>

namespace voxgleam::playback::mac_pair_output { class CallbackLease; }
namespace voxgleam::playback::mac_output {
class Lease;

// The optional paired native ABI distinguishes silence from a dropped block.
enum class SubmitBlock { audio, silence, drop };

// Both explicit AUHAL playback owners use this process-local slot. This
// excludes Analysis and paired playback, but is NOT a capture or live-rack
// grant. Paired playback must additionally hold the real Workbench lease.
class ProcessOutputSlot final {
    friend class Lease;
    friend class voxgleam::playback::mac_pair_output::CallbackLease;
    [[nodiscard]] static bool claim() noexcept { return !occupied_.test_and_set(std::memory_order_acq_rel); }
    static void release() noexcept { occupied_.clear(std::memory_order_release); }
    inline static std::atomic_flag occupied_{};
};
}
