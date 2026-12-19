// SPDX-License-Identifier: MIT
#pragma once
#if defined(VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_CONTROLS) && VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_CONTROLS
#include "apps/desktop/timeline_audition_controls.hpp"
#include "apps/desktop/timeline_project_executor.hpp"
#include "apps/desktop/timeline_workbench_audition_owner.hpp"
namespace voxgleam::desktop::timeline_workbench_audition {

// Compose only on a separately authorized profile. Queue is the SAME owner
// executor as the current timeline/native Wet observations, not a second
// playback-only authority. On Back/Close: Owner::deny() first; enqueue its
// service before tearing down the owner executor and its output counterpart.
[[nodiscard]] inline a::Controls::Host controls(std::shared_ptr<Owner> owner,
        timeline_project_executor::Serial::Queue enqueue,std::function<void()> paintOnGui) {
    // The caller supplies a SafePointer (or equivalent weak lifetime guard).
    // A pending GUI refresh must not retain a destroyed page.
    if(!owner || !enqueue || !paintOnGui)return {};
    const auto paint=[done=std::move(paintOnGui)]() noexcept {
        try {(void)juce::MessageManager::callAsync(done);} catch(...) {}
    };
    return {
        [owner]{return owner->projection();},
        [owner,enqueue](a::Ticket t,a::Controls::Completion done) {
            return enqueue([owner,t,done=std::move(done)] {
                if(done)done(owner->render(t));
            });
        },
        [owner,enqueue,paint](a::Ticket t,wet::Preview r) {
            // A single shared holder makes the queue callback copyable
            // without copying the potentially large stereo buffer.
            auto held=std::make_shared<wet::Preview>(std::move(r));
            return enqueue([owner,t,held=std::move(held),paint] {owner->stage(t,std::move(*held));paint();});
        },
        [owner,enqueue,paint](a::Command cmd) {
            return enqueue([owner,cmd,paint] {(void)owner->command(cmd);paint();});
        },
        [owner,enqueue,paint](a::Ticket t) {
            // The control already revoked t; no queued audio can consume
            // its permits even if the executor can't accept more work.
            (void)enqueue([owner,t,paint]{owner->discard(t);paint();});
        }
    };
}
}
#endif
