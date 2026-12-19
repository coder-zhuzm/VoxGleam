// SPDX-License-Identifier: MIT
// Explicit chooser inventory for the unmounted dedicated output profile.
#pragma once
#if defined(__APPLE__) && defined(VOXGLEAM_ENABLE_MAC_TIMELINE_NATIVE_OUTPUT_SEAM) && VOXGLEAM_ENABLE_MAC_TIMELINE_NATIVE_OUTPUT_SEAM
#include "apps/desktop/timeline_mac_output_graph.hpp"
#include "apps/desktop/timeline_mac_coreaudio_sdk.hpp"

namespace voxgleam::desktop::timeline_mac_output_graph {
// This is called ONLY behind Coordinator::review's explicit Open/Refresh
// gesture. Enumeration of HAL object identifiers is followed by OUTPUT-only
// stream-configuration queries. Never ask for input presence, input streams,
// an input/default object, play a test tone or start a native unit here.
[[nodiscard]] inline ep::Snapshot nativeOutputInventory(std::stop_token stop) noexcept try {
    namespace hal=voxgleam::rack::mac_endpoints::hal;
    if(stop.stop_requested())return {};
    const auto idsProperty=hal::property(kAudioHardwarePropertyDevices);
    UInt32 size{};
    if(AudioObjectGetPropertyDataSize(kAudioObjectSystemObject,&idsProperty,0,nullptr,&size)!=noErr ||
       size%sizeof(AudioDeviceID) || size/sizeof(AudioDeviceID)>4096)return {};
    std::vector<AudioDeviceID> ids(size/sizeof(AudioDeviceID));
    if(size && (AudioObjectGetPropertyData(kAudioObjectSystemObject,&idsProperty,0,nullptr,&size,ids.data())!=noErr ||
                size!=ids.size()*sizeof(AudioDeviceID)))return {};
    ep::Snapshot listed{true,{}};
    const native::CoreAudioSdk exact;
    for(const auto id:ids) {
        if(stop.stop_requested())return {};
        if(!id)continue;
        ep::Endpoint row;
        row.output=hal::port(id,kAudioDevicePropertyScopeOutput);
        if(row.output.channels!=2)continue; // do not read identity/other metadata for input-only or ambiguous objects
        Float64 rate{};
        if(!hal::get(id,hal::property(kAudioDevicePropertyNominalSampleRate),rate) ||
           (rate!=44100.0 && rate!=48000.0))continue;
        row.object=id;
        row.rate=static_cast<unsigned>(rate);
        row.uid=hal::stringProperty(id,kAudioDevicePropertyDeviceUID);
        row.name=hal::stringProperty(id,kAudioObjectPropertyName);
        row.transport=hal::transport(id);
        if(!row.name.empty() && exact.observeExactOutput(row))listed.rows.push_back(std::move(row));
    }
    if(stop.stop_requested())return {};
    return listed;
} catch(...) {return {};}
}
#endif
