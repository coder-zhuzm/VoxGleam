#include "coreaudio_catalog.hpp"
#include <CoreAudio/CoreAudio.h>
#include <CoreFoundation/CoreFoundation.h>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <cstring>
#include <vector>

namespace {
constexpr UInt32 maxDevices = 4096;
constexpr UInt32 maxListBytes = 1U << 20;
constexpr AudioObjectPropertyAddress address(AudioObjectPropertySelector selector,
    AudioObjectPropertyScope scope=kAudioObjectPropertyScopeGlobal) noexcept {
    return {selector,scope,kAudioObjectPropertyElementMain};
}
template<class T> bool read(AudioObjectID id,const AudioObjectPropertyAddress& a,T& out) {
    UInt32 bytes=sizeof(out);
    return AudioObjectGetPropertyData(id,&a,0,nullptr,&bytes,&out)==noErr && bytes==sizeof(out);
}
bool streamCount(AudioObjectID id, AudioObjectPropertyScope scope, bool& hasAudio) {
    const auto a=address(kAudioDevicePropertyStreamConfiguration,scope);
    hasAudio=false;
    if (!AudioObjectHasProperty(id,&a)) return true;
    UInt32 bytes{};
    auto status=AudioObjectGetPropertyDataSize(id,&a,0,nullptr,&bytes);
    if (status!=noErr || bytes<offsetof(AudioBufferList,mBuffers) || bytes>maxListBytes) return false;
    std::vector<std::byte> data(bytes);
    status=AudioObjectGetPropertyData(id,&a,0,nullptr,&bytes,data.data());
    if (status!=noErr || bytes>data.size() || bytes<offsetof(AudioBufferList,mBuffers)) return false;
    UInt32 n{};
    std::memcpy(&n,data.data(),sizeof(n));
    constexpr auto begin=offsetof(AudioBufferList,mBuffers);
    if (n > (bytes-begin)/sizeof(AudioBuffer)) return false;
    for (UInt32 i=0;i<n;++i) {
        AudioBuffer buffer{};
        std::memcpy(&buffer,data.data()+begin+i*sizeof(buffer),sizeof(buffer));
        hasAudio=hasAudio || buffer.mNumberChannels>0;
    }
    return true;
}
}
voxgleam::rack::core_audio::Catalog voxgleam::rack::core_audio::readCatalog(std::stop_token stop) noexcept try {
    if (stop.stop_requested()) return {{InventoryStatus::cancelled},{}};
    const auto devices=address(kAudioHardwarePropertyDevices);
    UInt32 bytes{};
    auto status=AudioObjectGetPropertyDataSize(kAudioObjectSystemObject,&devices,0,nullptr,&bytes);
    if (status!=noErr || bytes%sizeof(AudioDeviceID) || bytes/sizeof(AudioDeviceID)>maxDevices) {
        return {{InventoryStatus::failed,0,0,0,"device list size",static_cast<std::uint32_t>(status)},{}};
    }
    std::vector<AudioDeviceID> ids(bytes/sizeof(AudioDeviceID));
    if (bytes) status=AudioObjectGetPropertyData(kAudioObjectSystemObject,&devices,0,nullptr,&bytes,ids.data());
    if (status!=noErr || bytes>ids.size()*sizeof(AudioDeviceID) || bytes%sizeof(AudioDeviceID)) {
        return {{InventoryStatus::failed,0,0,0,"device list changed",static_cast<std::uint32_t>(status)},{}};
    }
    ids.resize(bytes/sizeof(AudioDeviceID));
    unsigned captures{}, outputs{}, candidates{};
    Catalog result;
    for (const auto id:ids) {
        if (stop.stop_requested()) return {{InventoryStatus::cancelled},{}};
        UInt32 alive{}, transport{};
        if (!read(id,address(kAudioDevicePropertyDeviceIsAlive),alive)) { continue; }
        if (!alive) continue;
        bool in{},out{};
        if (!streamCount(id,kAudioDevicePropertyScopeInput,in) ||
            !streamCount(id,kAudioDevicePropertyScopeOutput,out)) { continue; }
        captures+=static_cast<unsigned>(in);
        outputs+=static_cast<unsigned>(out);
        if (!in || !out) continue;
        if (!read(id,address(kAudioDevicePropertyTransportType),transport)) { continue; }
        if (transport==kAudioDeviceTransportTypeUnknown || transport==kAudioDeviceTransportTypeAggregate ||
            transport==kAudioDeviceTransportTypeVirtual) continue;
        CFStringRef uid{};
        const auto hasId=read(id,address(kAudioDevicePropertyDeviceUID),uid);
        std::array<char,1024> utf8{};
        const bool confirmed=hasId&&uid&&CFStringGetLength(uid)>0&&
            CFStringGetCString(uid,utf8.data(),utf8.size(),kCFStringEncodingUTF8)&&utf8[0]!='\0';
        if (uid) CFRelease(uid);
        if (!confirmed) continue;
        ++candidates;
        Float64 rawRate{}; UInt32 frames{};
        const bool known=read(id,address(kAudioDevicePropertyNominalSampleRate),rawRate)&&
            read(id,address(kAudioDevicePropertyBufferFrameSize),frames)&&std::isfinite(rawRate)&&
            rawRate>0&&rawRate<=std::numeric_limits<unsigned>::max()&&rawRate==std::trunc(rawRate);
        if (known && frames) result.duplex.push_back({utf8.data(),id,static_cast<unsigned>(rawRate),frames});
    }
    // No default-device lookup, configuration, IOProc, AudioUnit, or device identifier output.
    if (stop.stop_requested()) return {{InventoryStatus::cancelled},{}};
    result.summary={InventoryStatus::ok,captures,outputs,candidates};
    return result;
} catch (...) {
    return {{InventoryStatus::failed,0,0,0,"native inventory allocation",0},{}};
}

voxgleam::rack::Inventory voxgleam::rack::readEndpointInventory(std::stop_token stop) noexcept {
    return core_audio::readCatalog(stop).summary;
}
