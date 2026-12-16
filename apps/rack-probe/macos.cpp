#include <CoreAudio/CoreAudio.h>
#include <CoreFoundation/CoreFoundation.h>
#include <cstddef>
#include <cstdio>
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
int main() {
    const auto devices=address(kAudioHardwarePropertyDevices);
    UInt32 bytes{};
    auto status=AudioObjectGetPropertyDataSize(kAudioObjectSystemObject,&devices,0,nullptr,&bytes);
    if (status!=noErr || bytes%sizeof(AudioDeviceID) || bytes/sizeof(AudioDeviceID)>maxDevices) {
        std::fprintf(stderr,"macOS rack inventory failed to size device list (OSStatus %d)\n",static_cast<int>(status));
        return 1;
    }
    std::vector<AudioDeviceID> ids(bytes/sizeof(AudioDeviceID));
    if (bytes) status=AudioObjectGetPropertyData(kAudioObjectSystemObject,&devices,0,nullptr,&bytes,ids.data());
    if (status!=noErr || bytes>ids.size()*sizeof(AudioDeviceID) || bytes%sizeof(AudioDeviceID)) {
        std::fprintf(stderr,"macOS rack device list changed or is unavailable (OSStatus %d)\n",static_cast<int>(status));
        return 1;
    }
    ids.resize(bytes/sizeof(AudioDeviceID));
    unsigned captures{}, outputs{}, candidates{}, unresolved{};
    for (const auto id:ids) {
        UInt32 alive{}, transport{};
        if (!read(id,address(kAudioDevicePropertyDeviceIsAlive),alive)) { ++unresolved; continue; }
        if (!alive) continue;
        bool in{},out{};
        if (!streamCount(id,kAudioDevicePropertyScopeInput,in) ||
            !streamCount(id,kAudioDevicePropertyScopeOutput,out)) { ++unresolved; continue; }
        captures+=static_cast<unsigned>(in);
        outputs+=static_cast<unsigned>(out);
        if (!in || !out) continue;
        if (!read(id,address(kAudioDevicePropertyTransportType),transport)) { ++unresolved; continue; }
        if (transport==kAudioDeviceTransportTypeUnknown || transport==kAudioDeviceTransportTypeAggregate ||
            transport==kAudioDeviceTransportTypeVirtual) continue;
        CFStringRef uid{};
        const auto hasId=read(id,address(kAudioDevicePropertyDeviceUID),uid);
        const bool confirmed=hasId&&uid&&CFStringGetLength(uid)>0;
        if (uid) CFRelease(uid);
        if (confirmed) ++candidates;
        else ++unresolved;
    }
    // No default-device lookup, configuration, IOProc, AudioUnit, or device identifier output.
    std::printf("PASS read-only Core Audio inventory: %u capture, %u playback, %u duplex device candidates, %u unresolved; no stream opened\n",captures,outputs,candidates,unresolved);
}
