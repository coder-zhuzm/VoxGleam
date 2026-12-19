// SPDX-License-Identifier: MIT
#pragma once
#include "apps/timeline-audition-preview/visibility_fence.hpp"
#include <juce_gui_basics/juce_gui_basics.h>

namespace voxgleam::desktop::timeline_audition_preview {
struct NativeVisibility {
    virtual ~NativeVisibility()=default;
};
// Observe the exact NSWindow for this preview only. No device APIs. Native
// events call the fence synchronously, not on a queued main runloop block.
[[nodiscard]] std::unique_ptr<NativeVisibility> watchNativeVisibility(
    void* juceView,std::shared_ptr<VisibilityFence> fence) noexcept;

class WindowVisibility final:private juce::ComponentMovementWatcher {
public:
    [[nodiscard]] static std::unique_ptr<WindowVisibility> watch(juce::Component& component,
                     std::shared_ptr<VisibilityFence> fence) noexcept try {
        if(!fence || !component.isShowing() || !component.getWindowHandle())return {};
        auto guard=std::unique_ptr<WindowVisibility>(new WindowVisibility(component,std::move(fence)));
        return guard->native_?std::move(guard):std::unique_ptr<WindowVisibility>{};
    } catch(...) {return {};}
private:
    WindowVisibility(juce::Component& component,std::shared_ptr<VisibilityFence> fence)
        :ComponentMovementWatcher(&component),peer_(component.getWindowHandle()),fence_(std::move(fence)),
         native_(watchNativeVisibility(peer_,fence_)) {}
    // Juce registers this watcher with the entire ancestor chain (not just
    // the inner Workbench). Programmatic setVisible(false) reaches here via
    // the direct component visibility notification, before later refill.
    void componentVisibilityChanged() override {validate();}
    void componentPeerChanged() override {validate();}
    void componentMovedOrResized(bool,bool) override {}
    void componentBeingDeleted(juce::Component& component) override {
        if(getComponent()==&component)fence_->willHide();
        ComponentMovementWatcher::componentBeingDeleted(component);
    }
    void validate() const noexcept {
        const auto* exact=getComponent();
        if(!exact || !exact->isShowing() || exact->getWindowHandle()!=peer_)fence_->willHide();
    }
    void* const peer_;
    const std::shared_ptr<VisibilityFence> fence_;
    const std::unique_ptr<NativeVisibility> native_;
};
}
