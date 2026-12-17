// macOS SDK only. Replace the three read calls in this one test TU with a
// synthetic HAL. The unmodified adapter also links in mac_endpoint_registry_test.
#include <CoreAudio/CoreAudio.h>
#include <CoreFoundation/CoreFoundation.h>
#include <array>
#include <cstdint>
#include <cstring>
#include <cstdio>

namespace fake {
constexpr std::array<AudioDeviceID,6> devices{11,22,33,44,55,66};
unsigned reads{},unexpected{},flip{};
Boolean has(AudioObjectID,const AudioObjectPropertyAddress* a) {
    ++reads;
    if (a->mSelector!=kAudioDevicePropertyStreamConfiguration) ++unexpected;
    return true;
}
OSStatus size(AudioObjectID id,const AudioObjectPropertyAddress* a,UInt32,const void*,UInt32* bytes) {
    ++reads;
    if (id==kAudioObjectSystemObject && a->mSelector==kAudioHardwarePropertyDevices)
        *bytes=sizeof(devices);
    else if (a->mSelector==kAudioDevicePropertyStreamConfiguration)
        *bytes=sizeof(AudioBufferList);
    else { ++unexpected; return -1; }
    return noErr;
}
OSStatus data(AudioObjectID id,const AudioObjectPropertyAddress* a,UInt32,const void*,UInt32* bytes,void* out) {
    ++reads;
    const auto put=[&](const auto& value)->OSStatus {
        if (*bytes!=sizeof(value)) { ++unexpected; return -1; }
        std::memcpy(out,&value,sizeof(value));
        return noErr;
    };
    switch (a->mSelector) {
        case kAudioHardwarePropertyDevices: return put(devices);
        case kAudioDevicePropertyDeviceIsAlive: return put(UInt32(id!=55));
        case kAudioDevicePropertyDeviceUID:
        case kAudioObjectPropertyName: {
            if (id==66 && a->mSelector==kAudioDevicePropertyDeviceUID && ++flip>1) id=67;
            auto string=CFStringCreateWithFormat(nullptr,nullptr,CFSTR("%@%u"),
                a->mSelector==kAudioDevicePropertyDeviceUID?CFSTR("uid"):CFSTR("label"),id);
            return put(string);
        }
        case kAudioDevicePropertyTransportType: return put(UInt32(kAudioDeviceTransportTypeBuiltIn));
        case kAudioDevicePropertyDataSource: return put(UInt32(3));
        case kAudioDevicePropertyNominalSampleRate: return put(Float64(48000));
        case kAudioDevicePropertyStreamConfiguration: {
            const bool input=a->mScope==kAudioDevicePropertyScopeInput;
            if (!input && a->mScope!=kAudioDevicePropertyScopeOutput) ++unexpected;
            if (id==11 && !input) return -1; // Does not remove the good input scope.
            AudioBufferList list{};
            list.mNumberBuffers=id==44 && input?100:1; // corrupt input; preserve correct output
            list.mBuffers[0].mNumberChannels=input?(id==22?0:1):2;
            return put(list);
        }
        default: ++unexpected; return -1;
    }
}
}

#define AudioObjectGetPropertyData fake::data
#define AudioObjectGetPropertyDataSize fake::size
#define AudioObjectHasProperty fake::has
#include "core/rack/mac_endpoint_inventory.hpp"
#undef AudioObjectGetPropertyData
#undef AudioObjectGetPropertyDataSize
#undef AudioObjectHasProperty

int main() {
    using namespace voxgleam::rack::mac_endpoints;
    constexpr auto in=Side::input,out=Side::output;
    std::stop_source stop;
    stop.request_stop();
    if (readSnapshot(stop.get_token()).ok || fake::reads) return 1;
    const auto rows=readSnapshot({});
    if (!rows.ok || fake::unexpected || rows.rows.size()!=4 || !fake::reads) return 2;
    if (!rows.lookup(in,11) || rows.lookup(out,11) || rows.lookup(in,22) ||
        !rows.lookup(out,22) || !rows.lookup(in,33) || !rows.lookup(out,33) ||
        rows.lookup(in,44) || !rows.lookup(out,44) || rows.lookup(in,55) || rows.lookup(out,66)) return 3;
    if (rows.lookup(out,22)->output.channels!=2 || rows.lookup(in,11)->input.source!=3) return 4;
    std::puts("PASS synthetic Core Audio HAL: cancel, per-scope read failure, corrupt buffer count, "
              "input-only, output-only, duplex, dead endpoint, UID turnover; no physical I/O.");
}
