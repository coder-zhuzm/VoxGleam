// SPDX-License-Identifier: MIT
#pragma once
#include "apps/timeline-audition-preview/visibility_fence.hpp"
#include <memory>

namespace voxgleam::desktop::timeline_audition_preview {
struct NativeVisibility {
    virtual ~NativeVisibility()=default;
};
// Native window/app notifications deny this exact visit synchronously.
[[nodiscard]] std::unique_ptr<NativeVisibility> watchNativeVisibility(
    void* juceView,std::shared_ptr<VisibilityFence> fence) noexcept;
}
