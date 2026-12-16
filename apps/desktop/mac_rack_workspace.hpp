#pragma once
#ifndef VOXGLEAM_ENABLE_MAC_DEVICE_WORKSPACE
#define VOXGLEAM_ENABLE_MAC_DEVICE_WORKSPACE 0
#endif
#if defined(__APPLE__) && VOXGLEAM_ENABLE_MAC_DEVICE_WORKSPACE
#include "apps/desktop/exclusive_rack_workspace.hpp"
#include "apps/desktop/mac_microphone_status.hpp"
#include "apps/desktop/mac_rack_device_panel.hpp"

namespace desktop {
struct MacRackWorkspaceTraits final {
    using Page=MacRackDevicePanel;
    static constexpr const char* title="Mac 设备";
    static juce::Rectangle<int> bounds(juce::Rectangle<int> area) noexcept {
        return area.withHeight(juce::jmin(246,area.getHeight()));
    }
    static bool offerBacking(Page& page,const RackWithScenes& classic) {
        if (classic.selectingBackingPreview()) return false;
        page.offerBackingPreview(classic.selectedBackingPreview());
        return true;
    }
    static void stop(Page& page) { page.leave(); }
    static Page::ReadAccess access() noexcept { return &establishedAccess; }
private:
    static mac_rack_device::Access establishedAccess() noexcept {
        using namespace mac_rack_device;
        const auto existing=readExistingMicrophoneStatus();
        switch (existing.status) {
            case SystemMicPermission::undetermined:
            case SystemMicPermission::denied:
            case SystemMicPermission::restricted: return Access::notAuthorized;
            case SystemMicPermission::authorized:
                return existing.declaresMicrophoneUse?Access::authorized:Access::unknown;
            default: return Access::unknown;
        }
    }
};
using MacRackWorkspace=ExclusiveRackWorkspace<MacRackWorkspaceTraits>;
}
#endif
