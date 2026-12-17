#include "core/recording/mac_native_rate_input_sdk.hpp"

#if defined(__APPLE__) && defined(VOXGLEAM_BUILD_MAC_NATIVE_RATE_INPUT_PROBE) && VOXGLEAM_BUILD_MAC_NATIVE_RATE_INPUT_PROBE
#include <CoreAudio/CoreAudio.h>
#include <CoreFoundation/CoreFoundation.h>
#include <mach/mach_time.h>

namespace voxgleam::recording::mac_native_rate_input::sdk {
namespace {
constexpr AudioObjectPropertyAddress addr(AudioObjectPropertySelector which,
        AudioObjectPropertyScope scope=kAudioObjectPropertyScopeGlobal) noexcept {
    return {which,scope,kAudioObjectPropertyElementMain};
}
template<class T>
[[nodiscard]] bool get(AudioObjectID object,AudioObjectPropertyAddress address,T& dst) noexcept {
    UInt32 size=sizeof(T);
    return AudioObjectGetPropertyData(object,&address,0,nullptr,&size,&dst)==noErr && size==sizeof(T);
}
template<class T>
[[nodiscard]] bool optionalObject(AudioObjectID object,AudioObjectPropertyAddress address,
                                  std::optional<T>& dst) noexcept {
    if(!AudioObjectHasProperty(object,&address)) {dst.reset(); return true;}
    T id{};
    if(!get(object,address,id)) return false;
    dst=id;
    return true;
}
template<class T>
[[nodiscard]] bool getAU(AudioUnit unit,AudioUnitPropertyID prop,AudioUnitScope scope,
                         AudioUnitElement element,T& dst) noexcept {
    UInt32 size=sizeof(T);
    return AudioUnitGetProperty(unit,prop,scope,element,&dst,&size)==noErr && size==sizeof(T);
}
[[nodiscard]] bool exactUid(AudioDeviceID device,std::string_view uid) noexcept {
    if(!device || uid.empty() || uid.size()>4096 || uid.find('\0')!=std::string_view::npos) return false;
    CFStringRef found=nullptr;
    const bool read=get(device,addr(kAudioDevicePropertyDeviceUID),found);
    const auto expected=CFStringCreateWithBytes(kCFAllocatorDefault,reinterpret_cast<const UInt8*>(uid.data()),
        static_cast<CFIndex>(uid.size()),kCFStringEncodingUTF8,false);
    bool match=false;
    if(read && found && expected && CFEqual(found,expected)) {
        const auto address=addr(kAudioHardwarePropertyTranslateUIDToDevice);
        AudioDeviceID resolved{};
        UInt32 size=sizeof(resolved);
        match=AudioObjectGetPropertyData(kAudioObjectSystemObject,&address,sizeof(expected),&expected,
                                       &size,&resolved)==noErr && size==sizeof(resolved) && resolved==device;
    }
    if(found) CFRelease(found);
    if(expected) CFRelease(expected);
    return match;
}
[[nodiscard]] Transport physicalTransport(UInt32 code) noexcept {
    switch(code) {
        case kAudioDeviceTransportTypeBuiltIn: return Transport::builtIn;
        case kAudioDeviceTransportTypeUSB: return Transport::usb;
        case kAudioDeviceTransportTypeBluetooth: return Transport::bluetooth;
        case kAudioDeviceTransportTypeBluetoothLE: return Transport::bluetoothLE;
        default: return Transport::unsupported;
    }
}
[[nodiscard]] Format copy(const AudioStreamBasicDescription& f) noexcept {
    constexpr UInt32 planar=kAudioFormatFlagIsNonInterleaved;
    constexpr UInt32 nativePlanar=kAudioFormatFlagsNativeFloatPacked|planar;
    return {f.mSampleRate,f.mFormatID,f.mFormatFlags,f.mBytesPerPacket,f.mFramesPerPacket,
            f.mBytesPerFrame,f.mChannelsPerFrame,f.mBitsPerChannel,f.mFormatID==kAudioFormatLinearPCM,
            (f.mFormatFlags&planar)!=0,
            f.mFormatID==kAudioFormatLinearPCM && f.mFormatFlags==nativePlanar && !f.mReserved};
}
[[nodiscard]] std::optional<UnitReadback> readAU(AudioUnit unit,unsigned channels) noexcept {
    if(!unit || !channels || channels>maxChannels) return {};
    const auto component=AudioComponentInstanceGetComponent(unit);
    AudioComponentDescription d{};
    if(!component || AudioComponentGetDescription(component,&d)!=noErr ||
       d.componentType!=kAudioUnitType_Output || d.componentSubType!=kAudioUnitSubType_HALOutput ||
       d.componentManufacturer!=kAudioUnitManufacturer_Apple) return {};
    constexpr AudioUnitElement inputBus=1, outputBus=0;
    UnitReadback u;
    u.appleAUHAL=true;
    UInt32 enabled{}, output{};
    AudioStreamBasicDescription hardware{},client{};
    if(!getAU(unit,kAudioOutputUnitProperty_CurrentDevice,kAudioUnitScope_Global,0,u.device) ||
       !getAU(unit,kAudioOutputUnitProperty_EnableIO,kAudioUnitScope_Input,inputBus,enabled) ||
       !getAU(unit,kAudioOutputUnitProperty_EnableIO,kAudioUnitScope_Output,outputBus,output) ||
       !getAU(unit,kAudioUnitProperty_StreamFormat,kAudioUnitScope_Input,inputBus,hardware) ||
       !getAU(unit,kAudioUnitProperty_StreamFormat,kAudioUnitScope_Output,inputBus,client)) return {};
    u.inputEnabled=enabled==1;
    u.outputDisabled=output==0;
    u.hardwareSide=copy(hardware); u.clientSide=copy(client);
    UInt32 bytes=static_cast<UInt32>(channels*sizeof(SInt32));
    // Do not assume identity when readback is unsupported or omitted.
    if(AudioUnitGetProperty(unit,kAudioOutputUnitProperty_ChannelMap,kAudioUnitScope_Output,inputBus,
                           u.channelMap.data(),&bytes)!=noErr || bytes!=channels*sizeof(SInt32)) return {};
    u.mapEntries=channels;
    return u;
}
} // namespace

std::optional<Route> report(Object device,std::string_view uid) noexcept {
    if(!exactUid(device,uid)) return {};
    Route route;
    route.device=device;
    constexpr auto input=kAudioObjectPropertyScopeInput;
    constexpr auto inputStreams=addr(kAudioDevicePropertyStreams,input);
    UInt32 alive{},transport{},bytes{},direction{};
    AudioStreamBasicDescription physical{},client{};
    if(!get(device,addr(kAudioDevicePropertyDeviceIsAlive),alive) || alive!=1 ||
       !get(device,addr(kAudioDevicePropertyTransportType),transport) ||
       AudioObjectGetPropertyDataSize(device,&inputStreams,0,nullptr,&bytes)!=noErr ||
       bytes!=sizeof(AudioStreamID) || !get(device,inputStreams,route.stream) || !route.stream ||
       !get(device,addr(kAudioDevicePropertyNominalSampleRate),route.nominalRate) ||
       !get(device,addr(kAudioDevicePropertyBufferFrameSize),route.period) ||
       !optionalObject(device,addr(kAudioDevicePropertyDataSource,input),route.inputDataSource) ||
       !optionalObject(device,addr(kAudioDevicePropertyClockDomain),route.clockDomain) ||
       !get(route.stream,addr(kAudioStreamPropertyDirection),direction) || direction!=1 ||
       !get(route.stream,addr(kAudioStreamPropertyStartingChannel),route.firstChannel) ||
       !get(route.stream,addr(kAudioStreamPropertyPhysicalFormat),physical) ||
       !get(route.stream,addr(kAudioStreamPropertyVirtualFormat),client) ||
       !exactUid(device,uid)) return {};
    route.transport=physicalTransport(transport);
    route.physical=copy(physical); route.virtualFormat=copy(client);
    return route;
}

std::optional<Reading> read(const Selection& selected,AudioUnit unit) noexcept {
    const auto device=selected.offered.device;
    const auto before=report(device,selected.uid);
    if(!before) return {};
    const auto au=readAU(unit,before->virtualFormat.channels);
    Float64 measured{};
    if(!au || !get(device,addr(kAudioDevicePropertyActualSampleRate),measured)) return {};
    const auto laterAU=readAU(unit,before->virtualFormat.channels);
    const auto after=report(device,selected.uid);
    if(!after || *after!=*before || !laterAU || *au!=*laterAU) return {};
    return Reading{*after,*au,measured};
}
TickScale hostTickScale() noexcept {
    mach_timebase_info_data_t scale{};
    if(mach_timebase_info(&scale)!=KERN_SUCCESS) return {};
    return {scale.numer,scale.denom};
}
Stamp descriptor(const AudioTimeStamp* ts,unsigned frames,bool discontinuity) noexcept {
    if(!ts) return {0,0,frames,false,false,discontinuity};
    return {ts->mHostTime,ts->mSampleTime,frames,
            (ts->mFlags&kAudioTimeStampSampleTimeValid)!=0,
            (ts->mFlags&kAudioTimeStampHostTimeValid)!=0,discontinuity};
}
} // namespace voxgleam::recording::mac_native_rate_input::sdk
#endif
