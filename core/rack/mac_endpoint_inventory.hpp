#pragma once
#include "mac_endpoint_registry.hpp"
#ifdef __APPLE__
#include <CoreAudio/CoreAudio.h>
#include <CoreFoundation/CoreFoundation.h>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <stop_token>
#include <utility>

namespace voxgleam::rack::mac_endpoints {
namespace hal {
constexpr auto global=kAudioObjectPropertyScopeGlobal;
constexpr AudioObjectPropertyAddress property(AudioObjectPropertySelector id,
        AudioObjectPropertyScope scope=global) noexcept {
    return {id,scope,kAudioObjectPropertyElementMain};
}
template<typename T>
bool get(AudioObjectID id,AudioObjectPropertyAddress p,T& out) noexcept {
    UInt32 n=sizeof(out);
    return AudioObjectGetPropertyData(id,&p,0,nullptr,&n,&out)==noErr && n==sizeof(out);
}
inline std::string stringProperty(AudioObjectID id,AudioObjectPropertySelector key) {
    CFStringRef value{};
    const bool read=get(id,property(key),value);
    if (!value) return {};
    std::array<UInt8,1024> bytes{};
    const CFIndex length=read?CFStringGetLength(value):0;
    CFIndex used{};
    const bool ok=length>0 && length<=static_cast<CFIndex>(bytes.size()) &&
        CFStringGetBytes(value,CFRangeMake(0,length),kCFStringEncodingUTF8,0,false,
                         bytes.data(),static_cast<CFIndex>(bytes.size()),&used)==length &&
        used>0 && !std::memchr(bytes.data(),0,static_cast<std::size_t>(used));
    CFRelease(value);
    return ok?std::string(reinterpret_cast<const char*>(bytes.data()),static_cast<std::size_t>(used)):std::string{};
}
inline Port port(AudioObjectID id,AudioObjectPropertyScope scope) {
    const auto p=property(kAudioDevicePropertyStreamConfiguration,scope);
    constexpr auto start=offsetof(AudioBufferList,mBuffers);
    UInt32 size{};
    if (!AudioObjectHasProperty(id,&p) ||
        AudioObjectGetPropertyDataSize(id,&p,0,nullptr,&size)!=noErr ||
        size<start || size>(1u<<20)) return {};
    std::vector<std::byte> bytes(size);
    if (AudioObjectGetPropertyData(id,&p,0,nullptr,&size,bytes.data())!=noErr ||
        size<start || size>bytes.size()) return {};
    UInt32 count{};
    std::memcpy(&count,bytes.data(),sizeof(count));
    if (count>(size-start)/sizeof(AudioBuffer)) return {};
    Port result;
    for (UInt32 i=0;i<count;++i) {
        AudioBuffer item{};
        std::memcpy(&item,bytes.data()+start+i*sizeof(item),sizeof(item));
        if (item.mNumberChannels>std::numeric_limits<unsigned>::max()-result.channels) return {};
        result.channels+=item.mNumberChannels;
    }
    UInt32 source{};
    if (result.channels && get(id,property(kAudioDevicePropertyDataSource,scope),source))
        result.source=source;
    return result;
}
inline Transport transport(AudioObjectID id) noexcept {
    UInt32 type{};
    if (!get(id,property(kAudioDevicePropertyTransportType),type)) return Transport::other;
    switch (type) {
        case kAudioDeviceTransportTypeBuiltIn: return Transport::builtIn;
        case kAudioDeviceTransportTypeUSB: return Transport::usb;
        case kAudioDeviceTransportTypeBluetooth:
        case kAudioDeviceTransportTypeBluetoothLE: return Transport::bluetooth;
        case kAudioDeviceTransportTypeAggregate: return Transport::aggregate;
        case kAudioDeviceTransportTypeVirtual: return Transport::virtualDevice;
        default: return Transport::other;
    }
}
}

// Explicit refresh on a non-audio worker. No default lookup, setters, stream
// creation or permission request. Probe each scope independently: a missing
// output scope must not hide a microphone (or vice versa).
inline Snapshot readSnapshot(std::stop_token stop) noexcept try {
    if (stop.stop_requested()) return {};
    const auto p=hal::property(kAudioHardwarePropertyDevices);
    UInt32 size{};
    if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject,&p,0,nullptr,&size)!=noErr ||
        size%sizeof(AudioDeviceID) || size/sizeof(AudioDeviceID)>4096) return {};
    std::vector<AudioDeviceID> ids(size/sizeof(AudioDeviceID));
    if (size && (AudioObjectGetPropertyData(kAudioObjectSystemObject,&p,0,nullptr,&size,ids.data())!=noErr ||
                 size!=ids.size()*sizeof(AudioDeviceID))) return {};
    Snapshot result;
    for (auto id:ids) {
        if (stop.stop_requested()) return {};
        UInt32 alive{};
        if (!id || !hal::get(id,hal::property(kAudioDevicePropertyDeviceIsAlive),alive) || !alive) continue;
        Endpoint row;
        row.object=id;
        row.uid=hal::stringProperty(id,kAudioDevicePropertyDeviceUID);
        if (row.uid.empty()) continue;
        row.input=hal::port(id,kAudioDevicePropertyScopeInput);
        row.output=hal::port(id,kAudioDevicePropertyScopeOutput);
        if (!row.input.channels && !row.output.channels) continue;
        row.name=hal::stringProperty(id,kAudioObjectPropertyName);
        row.transport=hal::transport(id);
        Float64 rate{};
        if (hal::get(id,hal::property(kAudioDevicePropertyNominalSampleRate),rate) &&
            std::isfinite(rate) && rate>0 && rate<=std::numeric_limits<unsigned>::max() && rate==std::trunc(rate))
            row.rate=static_cast<unsigned>(rate);
        if (!row.name.empty() && row.uid==hal::stringProperty(id,kAudioDevicePropertyDeviceUID) &&
            hal::get(id,hal::property(kAudioDevicePropertyDeviceIsAlive),alive) && alive)
            result.rows.push_back(std::move(row));
    }
    result.ok=!stop.stop_requested();
    return result;
} catch (...) { return {}; }

}
#endif
