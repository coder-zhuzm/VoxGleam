#pragma once
#ifndef VOXGLEAM_ENABLE_WINDOWS_DEVICE_WORKSPACE
#define VOXGLEAM_ENABLE_WINDOWS_DEVICE_WORKSPACE 0
#endif
#if defined(_WIN32) && VOXGLEAM_ENABLE_WINDOWS_DEVICE_WORKSPACE
#include "apps/desktop/exclusive_rack_workspace.hpp"
#include "apps/desktop/win_monitor_lab_panel.hpp"

namespace desktop {
struct WinRackWorkspaceTraits final {
    using Page=WinMonitorLabPanel;
    static constexpr const char* title="Windows 设备";
    static juce::Rectangle<int> bounds(juce::Rectangle<int> area) noexcept { return area; }
    static void stop(Page& page) { page.requestLeave(); }
    // No trusted, non-prompting OS permission source is installed in the
    // desktop. A checkbox is never evidence of microphone authorization.
    static Page::ReadAccess access() noexcept { return nullptr; }
};
using WinRackWorkspace=ExclusiveRackWorkspace<WinRackWorkspaceTraits>;
}
#endif
