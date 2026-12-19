// SPDX-License-Identifier: MIT
#pragma once
#include <atomic>
#include <functional>
#include <utility>

namespace voxgleam::desktop::timeline_audition_preview {
// One fence per mounted Visit. Hide, miniaturize, peer loss and close can
// converge; there is no show/focus event that can reverse this transition.
class VisibilityFence final {
public:
    explicit VisibilityFence(std::function<void()> deny):deny_(std::move(deny)) {}
    void willHide() noexcept {
        if(fired_.exchange(true,std::memory_order_acq_rel))return;
        try {if(deny_)deny_();}catch(...) {}
    }
private:
    const std::function<void()> deny_;
    std::atomic_bool fired_{};
};
}
