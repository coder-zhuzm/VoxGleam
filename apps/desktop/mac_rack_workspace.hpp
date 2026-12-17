#pragma once
#ifndef VOXGLEAM_ENABLE_MAC_DEVICE_WORKSPACE
#define VOXGLEAM_ENABLE_MAC_DEVICE_WORKSPACE 0
#endif
#if defined(__APPLE__) && VOXGLEAM_ENABLE_MAC_DEVICE_WORKSPACE
#include "apps/desktop/exclusive_rack_workspace.hpp"
#if defined(VOXGLEAM_ENABLE_MAC_LIVE_RACK) && VOXGLEAM_ENABLE_MAC_LIVE_RACK
#include "apps/desktop/mac_microphone_status.hpp"
#include "apps/desktop/mac_rack_device_panel.hpp"
#else
#include "apps/desktop/mac_endpoint_picker.hpp"
#include "core/rack/mac_endpoint_inventory.hpp"
#endif

namespace desktop {
struct MacRackWorkspaceTraits final {
    static constexpr const char* title="Mac 设备";
    static juce::Rectangle<int> bounds(juce::Rectangle<int> area) noexcept {
        return area.withHeight(juce::jmin(246,area.getHeight()));
    }
#if defined(VOXGLEAM_ENABLE_MAC_LIVE_RACK) && VOXGLEAM_ENABLE_MAC_LIVE_RACK
    using Page=MacRackDevicePanel;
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
#else
    using Page=MacEndpointPicker;
    static void stop(Page& page) { page.leave(); }
    static Page::Reader access() noexcept { return &voxgleam::rack::mac_endpoints::readSnapshot; }
#endif
};
using MacRackWorkspace=ExclusiveRackWorkspace<MacRackWorkspaceTraits>;
}
#endif
