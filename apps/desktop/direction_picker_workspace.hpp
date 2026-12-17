#pragma once
#ifndef VOXGLEAM_ENABLE_DIRECTION_DEVICE_PICKER
#define VOXGLEAM_ENABLE_DIRECTION_DEVICE_PICKER 0
#endif
#include "apps/desktop/exclusive_rack_workspace.hpp"

namespace desktop {
// Traits expose an inventory-only page, never a live rack, a permission
// provider, or the endpoint token consumed by Analysis playback.
template<class Picker, auto Read>
struct DirectionPickerTraits final {
    using Page=Picker;
    static constexpr bool selectionOnly=true;
    static constexpr const char* title="音频设备";
    static juce::Rectangle<int> bounds(juce::Rectangle<int> area) noexcept { return area.reduced(9,4); }
    static void stop(Page& page) { page.leave(); }
    static auto access() noexcept { return Read; }
};
}

#if VOXGLEAM_ENABLE_DIRECTION_DEVICE_PICKER && defined(__APPLE__)
#include "apps/desktop/mac_endpoint_picker.hpp"
#include "core/rack/mac_endpoint_inventory.hpp"
namespace desktop {
using DirectionPickerWorkspace=ExclusiveRackWorkspace<DirectionPickerTraits<
    MacEndpointPicker,&voxgleam::rack::mac_endpoints::readSnapshot>>;
}
#elif VOXGLEAM_ENABLE_DIRECTION_DEVICE_PICKER && defined(_WIN32)
#include "apps/desktop/win_device_picker_panel.hpp"
namespace desktop {
inline voxgleam::rack::wasapi::CatalogRead readWindowsDirectionDevices(std::stop_token stop) noexcept {
    return voxgleam::rack::wasapi::readEndpointCatalog({},stop);
}
using DirectionPickerWorkspace=ExclusiveRackWorkspace<DirectionPickerTraits<
    WinDevicePickerPanel,&readWindowsDirectionDevices>>;
}
#endif
