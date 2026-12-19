#pragma once
#if defined(__APPLE__) && (!defined(VOXGLEAM_ENABLE_MAC_LIVE_RACK) || !VOXGLEAM_ENABLE_MAC_LIVE_RACK)
#include "mac_output_lease.hpp"
#include "core/rack/mac_endpoint_inventory.hpp"
#include <AudioToolbox/AudioToolbox.h>
#include <AudioUnit/AudioUnit.h>
#include <unistd.h>

namespace voxgleam::playback::mac_output {

// Output only, for offline clips. Only the AU's properties are configured.
// No default-output unit, mic, device rate/buffer change or hardware takeover.
template<class Route>
class BasicUnit final {
    using Token=typename Route::Token;
    static constexpr auto global=kAudioUnitScope_Global;
    static constexpr auto input=kAudioUnitScope_Input;
    static constexpr auto output=kAudioUnitScope_Output;
    static constexpr auto outScope=kAudioDevicePropertyScopeOutput;
    struct Watch { AudioObjectID device; AudioObjectPropertyAddress address; };
public:
    BasicUnit()=default;
    BasicUnit(const BasicUnit&)=delete;
    BasicUnit& operator=(const BasicUnit&)=delete;
    ~BasicUnit() { (void)close(); }

    // Called after the user presses play and the lease has rechecked the
    // snapshot. Failure at any stage must go through close(), never fallback.
    bool start(const Endpoint& device,unsigned rate,Token key) noexcept {
        if (!key || unit_ || token_ || !Route::supported(device)) return false;
        token_=key;
        const auto id=device.object;
        const auto hog=rack::mac_endpoints::hal::property(kAudioDevicePropertyHogMode);
        pid_t pid{};
        if (AudioObjectHasProperty(id,&hog) &&
            (!rack::mac_endpoints::hal::get(id,hog,pid) || (pid!=-1 && pid!=getpid()))) return false;

        const AudioComponentDescription description{
            kAudioUnitType_Output,kAudioUnitSubType_HALOutput,kAudioUnitManufacturer_Apple,0,0};
        const auto component=AudioComponentFindNext(nullptr,&description);
        if (!component || AudioComponentInstanceNew(component,&unit_)!=noErr || !unit_) return false;
        if (!set(kAudioOutputUnitProperty_EnableIO,input,1,UInt32{0}) ||
            !set(kAudioOutputUnitProperty_EnableIO,output,0,UInt32{1}) ||
            !set(kAudioOutputUnitProperty_CurrentDevice,global,0,id)) return false;
        AudioStreamBasicDescription format{};
        format.mSampleRate=rate;
        format.mFormatID=kAudioFormatLinearPCM;
        format.mFormatFlags=static_cast<AudioFormatFlags>(kAudioFormatFlagsNativeFloatPacked) | static_cast<AudioFormatFlags>(kAudioFormatFlagIsNonInterleaved);
        format.mBitsPerChannel=32;
        format.mChannelsPerFrame=device.output.channels;
        format.mFramesPerPacket=1;
        format.mBytesPerFrame=format.mBytesPerPacket=sizeof(float);
        const AURenderCallbackStruct callback{&render,cookie()};
        if (!set(kAudioUnitProperty_StreamFormat,input,0,format) ||
            !set(kAudioUnitProperty_SetRenderCallback,input,0,callback) ||
            AudioUnitInitialize(unit_)!=noErr) return false;
        initialised_=true;

        using rack::mac_endpoints::hal::property;
        if (!watch(kAudioObjectSystemObject,property(kAudioHardwarePropertyDevices)) ||
            !watch(id,property(kAudioDevicePropertyDeviceIsAlive)) ||
            !watch(id,property(kAudioDevicePropertyDeviceUID)) ||
            !watch(id,property(kAudioDevicePropertyStreamConfiguration,outScope)) ||
            !watch(id,property(kAudioDevicePropertyNominalSampleRate))) return false;
        const auto source=property(kAudioDevicePropertyDataSource,outScope);
        if (AudioObjectHasProperty(id,&source) && !watch(id,source)) return false;
        if (AudioUnitAddPropertyListener(unit_,kAudioOutputUnitProperty_CurrentDevice,
                                         &unitChanged,cookie())!=noErr) return false;
        if (!verified(device,format)) return false;
        attempted_=true;
        // Its player is still paused; the user command can unmute only
        // after a second identity, direction and format check.
        if (AudioOutputUnitStart(unit_)!=noErr || !verified(device,format)) return false;
        return running();
    }
    bool running() const noexcept {
        UInt32 active{};
        return unit_ && get(kAudioOutputUnitProperty_IsRunning,global,0,active) && active==1;
    }
    bool close() noexcept {
        Route::revoke(token_);
        if (attempted_) {
            if (AudioOutputUnitStop(unit_)!=noErr) return false;
            attempted_=false;
        }
        while (count_) {
            const auto& w=watches_[count_-1];
            if (AudioObjectRemovePropertyListener(w.device,&w.address,&changed,cookie())!=noErr) return false;
            --count_;
        }
        if (initialised_) {
            if (AudioUnitUninitialize(unit_)!=noErr) return false;
            initialised_=false;
        }
        if (unit_ && AudioComponentInstanceDispose(unit_)!=noErr) return false;
        unit_=nullptr;
        token_=0;
        return true;
    }
    static OSStatus render(void* context,AudioUnitRenderActionFlags* flags,const AudioTimeStamp*,
                           UInt32 bus,UInt32 frames,AudioBufferList* data) noexcept {
        const auto key=reinterpret_cast<Token>(context);
        const auto invalid=[&]() -> OSStatus {
            Route::revoke(key);
            if (flags) *flags|=kAudioUnitRenderAction_OutputIsSilence;
            return kAudio_ParamError;
        };
        if (!data || bus!=0 || !frames || frames>32768 ||
            !data->mNumberBuffers || data->mNumberBuffers>2) return invalid();
        std::array<float*,2> out{};
        for (UInt32 i=0;i<data->mNumberBuffers;++i) {
            const auto& buffer=data->mBuffers[i];
            if (!buffer.mData || buffer.mNumberChannels!=1 ||
                buffer.mDataByteSize!=frames*sizeof(float) ||
                reinterpret_cast<Token>(buffer.mData)%alignof(float)) return invalid();
            out[i]=static_cast<float*>(buffer.mData);
        }
        if constexpr (requires { Route::renderDevice(key,out.data(),data->mNumberBuffers,frames); }) {
            const auto outcome=Route::renderDevice(key,out.data(),data->mNumberBuffers,frames);
            if (flags && outcome!=SubmitBlock::audio) *flags|=kAudioUnitRenderAction_OutputIsSilence;
            return outcome==SubmitBlock::drop?static_cast<OSStatus>(kAudio_ParamError):
                                              static_cast<OSStatus>(noErr);
        } else {
            if (!Route::render(key,out.data(),data->mNumberBuffers,frames) && flags)
                *flags|=kAudioUnitRenderAction_OutputIsSilence;
            return noErr; // preserve the old Analysis callback behavior
        }
    }
private:
    template<class T> bool set(AudioUnitPropertyID p,AudioUnitScope scope,UInt32 bus,const T& value) {
        return AudioUnitSetProperty(unit_,p,scope,bus,&value,sizeof(T))==noErr;
    }
    template<class T> bool get(AudioUnitPropertyID p,AudioUnitScope scope,UInt32 bus,T& value) const {
        UInt32 n=sizeof(T);
        return AudioUnitGetProperty(unit_,p,scope,bus,&value,&n)==noErr && n==sizeof(T);
    }
    bool verified(const Endpoint& device,const AudioStreamBasicDescription& expected) const noexcept {
        UInt32 in{},out{},id{};
        AudioStreamBasicDescription fmt{};
        return get(kAudioOutputUnitProperty_EnableIO,input,1,in) && in==0 &&
            get(kAudioOutputUnitProperty_EnableIO,output,0,out) && out==1 &&
            get(kAudioOutputUnitProperty_CurrentDevice,global,0,id) && id==device.object &&
            get(kAudioUnitProperty_StreamFormat,input,0,fmt) && fmt.mSampleRate==expected.mSampleRate &&
            fmt.mFormatID==expected.mFormatID && fmt.mFormatFlags==expected.mFormatFlags &&
            fmt.mBytesPerFrame==expected.mBytesPerFrame && fmt.mBytesPerPacket==expected.mBytesPerPacket &&
            fmt.mBitsPerChannel==expected.mBitsPerChannel && fmt.mFramesPerPacket==expected.mFramesPerPacket &&
            fmt.mChannelsPerFrame==expected.mChannelsPerFrame &&
            rack::mac_endpoints::readSnapshot({}).retain(Side::output,&device)==device.object;
    }
    void* cookie() const noexcept { return reinterpret_cast<void*>(token_); }
    static OSStatus changed(AudioObjectID,UInt32,const AudioObjectPropertyAddress*,void* tag) noexcept {
        Route::revoke(reinterpret_cast<Token>(tag));
        return noErr;
    }
    static void unitChanged(void* tag,AudioUnit,AudioUnitPropertyID,AudioUnitScope,AudioUnitElement) noexcept {
        Route::revoke(reinterpret_cast<Token>(tag));
    }
    bool watch(AudioObjectID id,AudioObjectPropertyAddress p) noexcept {
        if (count_==watches_.size() || AudioObjectAddPropertyListener(id,&p,&changed,cookie())!=noErr)
            return false;
        watches_[count_++]={id,p};
        return true;
    }
    AudioUnit unit_{};
    Token token_{};
    std::array<Watch,6> watches_{};
    std::size_t count_{};
    bool attempted_{},initialised_{};
};

// Default Analysis retains its existing mono processor and callback contract.
using Unit=BasicUnit<Lease>;

}
#endif
