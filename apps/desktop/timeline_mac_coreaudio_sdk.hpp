// SPDX-License-Identifier: MIT
// Explicit opt-in SDK binding only; never included by the existing app.
#pragma once
#if defined(__APPLE__) && defined(VOXGLEAM_ENABLE_MAC_TIMELINE_NATIVE_OUTPUT_SEAM) && VOXGLEAM_ENABLE_MAC_TIMELINE_NATIVE_OUTPUT_SEAM
#include "apps/desktop/timeline_mac_output_boundary.hpp"
#include "core/rack/mac_endpoint_inventory.hpp" // HAL primitives only; never its inventory reader
#include <AudioToolbox/AudioToolbox.h>
#include <AudioUnit/AudioUnit.h>
#include <unistd.h>

namespace voxgleam::desktop::timeline_mac_output_boundary {
namespace hal=voxgleam::rack::mac_endpoints::hal;

class CoreAudioSdk final {
    static constexpr auto global=kAudioUnitScope_Global;
    static constexpr auto input=kAudioUnitScope_Input;
    static constexpr auto output=kAudioUnitScope_Output;
    static constexpr auto outputObject=kAudioDevicePropertyScopeOutput;
    struct Watch {
        AudioObjectID device;
        AudioObjectPropertyAddress address;
    };
public:
    CoreAudioSdk()=default;
    CoreAudioSdk(const CoreAudioSdk&)=delete;
    CoreAudioSdk& operator=(const CoreAudioSdk&)=delete;

    // Only the exact object selected by the route. No kAudioHardwarePropertyDevices,
    // default lookup, input stream properties, or any hardware setters.
    [[nodiscard]] bool observeExactOutput(const route::endpoints::Endpoint& expected) const noexcept try {
        if(!expected.object || expected.uid.empty() || expected.output.channels!=2)return false;
        const auto id=expected.object;
        UInt32 alive{};
        Float64 rate{};
        const auto aliveProperty=hal::property(kAudioDevicePropertyDeviceIsAlive);
        const auto hogProperty=hal::property(kAudioDevicePropertyHogMode);
        const auto sourceProperty=hal::property(kAudioDevicePropertyDataSource,outputObject);
        if(!hal::get(id,aliveProperty,alive) || alive!=1 ||
           hal::stringProperty(id,kAudioDevicePropertyDeviceUID)!=expected.uid)return false;
        if(AudioObjectHasProperty(id,&hogProperty)) {
            pid_t pid{};
            if(!hal::get(id,hogProperty,pid) || (pid!=-1 && pid!=::getpid()))return false;
        }
        const auto current=hal::port(id,outputObject);
        if(current.channels!=2 || current!=expected.output || hal::transport(id)!=expected.transport ||
           !hal::get(id,hal::property(kAudioDevicePropertyNominalSampleRate),rate) ||
           rate!=static_cast<Float64>(expected.rate))return false;
        if(AudioObjectHasProperty(id,&sourceProperty)) {
            UInt32 source{};
            if(!hal::get(id,sourceProperty,source) || source!=expected.output.source)return false;
        }
        return hal::get(id,aliveProperty,alive) && alive==1 &&
               hal::stringProperty(id,kAudioDevicePropertyDeviceUID)==expected.uid;
    } catch(...) {return false;}

    [[nodiscard]] bool createOutputHAL() noexcept {
        if(unit_)return false;
        const AudioComponentDescription halOutput{
            kAudioUnitType_Output,kAudioUnitSubType_HALOutput,kAudioUnitManufacturer_Apple,0,0};
        const auto component=AudioComponentFindNext(nullptr,&halOutput);
        return component && AudioComponentInstanceNew(component,&unit_)==noErr && unit_;
    }
    [[nodiscard]] bool disableInputBusOne() noexcept {
        return set(kAudioOutputUnitProperty_EnableIO,input,1,UInt32{0});
    }
    [[nodiscard]] bool enableOutputBusZero() noexcept {
        return set(kAudioOutputUnitProperty_EnableIO,output,0,UInt32{1});
    }
    [[nodiscard]] bool bindOutputObject(std::uint32_t exact) noexcept {
        return exact && set(kAudioOutputUnitProperty_CurrentDevice,global,0,AudioDeviceID(exact));
    }
    [[nodiscard]] bool planarStereo(unsigned rate) noexcept {
        // AU input scope on output BUS ZERO is the app-supplied playback
        // format, not an enabled hardware input/microphone.
        return (rate==44100 || rate==48000) && set(kAudioUnitProperty_StreamFormat,input,0,format(rate));
    }
    [[nodiscard]] bool installRender(Token token) noexcept {
        if(!token || token_)return false;
        token_=token;
        const AURenderCallbackStruct sink{&render,reinterpret_cast<void*>(token)};
        return set(kAudioUnitProperty_SetRenderCallback,input,0,sink);
    }
    [[nodiscard]] bool initialize() noexcept {return unit_ && AudioUnitInitialize(unit_)==noErr;}
    [[nodiscard]] bool watchExactOutput(const route::endpoints::Endpoint& e,Token token) noexcept {
        if(!unit_ || !e.object || !token || token_!=token)return false;
        const auto source=hal::property(kAudioDevicePropertyDataSource,outputObject);
        const auto hog=hal::property(kAudioDevicePropertyHogMode);
        if(!watch(e.object,hal::property(kAudioDevicePropertyDeviceIsAlive)) ||
           !watch(e.object,hal::property(kAudioDevicePropertyDeviceUID)) ||
           !watch(e.object,hal::property(kAudioDevicePropertyNominalSampleRate)) ||
           !watch(e.object,hal::property(kAudioDevicePropertyTransportType)) ||
           !watch(e.object,hal::property(kAudioDevicePropertyStreamConfiguration,outputObject)) ||
           (AudioObjectHasProperty(e.object,&source) && !watch(e.object,source)) ||
           (AudioObjectHasProperty(e.object,&hog) && !watch(e.object,hog)))return false;
        constexpr std::array<AudioUnitPropertyID,3> properties{
            kAudioOutputUnitProperty_CurrentDevice,kAudioUnitProperty_StreamFormat,kAudioOutputUnitProperty_EnableIO};
        for(const auto id:properties) {
            if(AudioUnitAddPropertyListener(unit_,id,&unitChanged,cookie())!=noErr)return false;
            props_[propsCount_++]=id;
        }
        return true;
    }
    [[nodiscard]] bool verifyOutputUnit(std::uint32_t identity,unsigned rate) const noexcept {
        const auto requested=format(rate);
        AudioStreamBasicDescription active{};
        UInt32 capture{},playback{};
        AudioDeviceID device{};
        return identity && (rate==44100 || rate==48000) &&
               get(kAudioOutputUnitProperty_EnableIO,input,1,capture) && capture==0 &&
               get(kAudioOutputUnitProperty_EnableIO,output,0,playback) && playback==1 &&
               get(kAudioOutputUnitProperty_CurrentDevice,global,0,device) && device==identity &&
               get(kAudioUnitProperty_StreamFormat,input,0,active) &&
               active.mFormatID==requested.mFormatID && active.mFormatFlags==requested.mFormatFlags &&
               active.mSampleRate==requested.mSampleRate && active.mBytesPerPacket==requested.mBytesPerPacket &&
               active.mBytesPerFrame==requested.mBytesPerFrame && active.mFramesPerPacket==requested.mFramesPerPacket &&
               active.mBitsPerChannel==requested.mBitsPerChannel && active.mChannelsPerFrame==requested.mChannelsPerFrame;
    }
    [[nodiscard]] bool startOutput() noexcept {return unit_ && AudioOutputUnitStart(unit_)==noErr;}
    [[nodiscard]] bool running() const noexcept {
        UInt32 started{};
        return get(kAudioOutputUnitProperty_IsRunning,global,0,started) && started==1;
    }
    [[nodiscard]] bool stopOutput() noexcept {
        UInt32 started{};
        return unit_ && AudioOutputUnitStop(unit_)==noErr &&
               get(kAudioOutputUnitProperty_IsRunning,global,0,started) && started==0;
    }
    [[nodiscard]] bool unwatch() noexcept {
        while(propsCount_) {
            if(AudioUnitRemovePropertyListenerWithUserData(unit_,props_[propsCount_-1],&unitChanged,cookie())!=noErr)
                return false;
            --propsCount_;
        }
        while(count_) {
            const auto& w=watches_[count_-1];
            if(AudioObjectRemovePropertyListener(w.device,&w.address,&deviceChanged,cookie())!=noErr)return false;
            --count_;
        }
        return true;
    }
    [[nodiscard]] bool uninitialize() noexcept {
        if(!unit_)return true;
        const auto status=AudioUnitUninitialize(unit_);
        return status==noErr || status==kAudioUnitErr_Uninitialized;
    }
    [[nodiscard]] bool removeRender() noexcept {
        if(!unit_)return true;
        const AURenderCallbackStruct none{};
        return set(kAudioUnitProperty_SetRenderCallback,input,0,none);
    }
    [[nodiscard]] bool dispose() noexcept {
        if(unit_ && AudioComponentInstanceDispose(unit_)!=noErr)return false;
        unit_=nullptr;token_=0;return true;
    }
private:
    template<class T> bool set(AudioUnitPropertyID key,AudioUnitScope scope,AudioUnitElement element,const T& value) noexcept {
        return unit_ && AudioUnitSetProperty(unit_,key,scope,element,&value,sizeof(value))==noErr;
    }
    template<class T> bool get(AudioUnitPropertyID key,AudioUnitScope scope,AudioUnitElement element,T& out) const noexcept {
        UInt32 size=sizeof(out);
        return unit_ && AudioUnitGetProperty(unit_,key,scope,element,&out,&size)==noErr && size==sizeof(out);
    }
    [[nodiscard]] static AudioStreamBasicDescription format(unsigned rate) noexcept {
        AudioStreamBasicDescription fmt{};
        fmt.mSampleRate=rate;
        fmt.mFormatID=kAudioFormatLinearPCM;
        fmt.mFormatFlags=static_cast<AudioFormatFlags>(kAudioFormatFlagsNativeFloatPacked) |
                         static_cast<AudioFormatFlags>(kAudioFormatFlagIsNonInterleaved);
        fmt.mBytesPerPacket=fmt.mBytesPerFrame=sizeof(float);
        fmt.mBitsPerChannel=32;
        fmt.mFramesPerPacket=1;
        fmt.mChannelsPerFrame=2;
        return fmt;
    }
    void* cookie() const noexcept {return reinterpret_cast<void*>(token_);}
    [[nodiscard]] bool watch(AudioObjectID id,AudioObjectPropertyAddress p) noexcept {
        if(count_==watches_.size() || AudioObjectAddPropertyListener(id,&p,&deviceChanged,cookie())!=noErr)return false;
        watches_[count_++]={id,p};return true;
    }
    static OSStatus deviceChanged(AudioObjectID,UInt32,const AudioObjectPropertyAddress*,void* tag) noexcept {
        CallbackRegistry::revoke(reinterpret_cast<Token>(tag));return noErr;
    }
    static void unitChanged(void* tag,AudioUnit,AudioUnitPropertyID,AudioUnitScope,AudioUnitElement) noexcept {
        CallbackRegistry::revoke(reinterpret_cast<Token>(tag));
    }
    static OSStatus render(void* refcon,AudioUnitRenderActionFlags* flags,const AudioTimeStamp*,
                           UInt32 bus,UInt32 frames,AudioBufferList* list) noexcept {
        const auto key=reinterpret_cast<Token>(refcon);
        return CallbackRegistry::insideNativeThunk(key,static_cast<OSStatus>(kAudioUnitErr_CannotDoInCurrentContext),
            [&](const CallbackRegistry::Entered& entered) noexcept -> OSStatus {
                if(bus!=0 || !list || list->mNumberBuffers!=2 || list->mBuffers[0].mNumberChannels!=1 ||
                   list->mBuffers[1].mNumberChannels!=1) {
                    entered.fault();return kAudio_ParamError;
                }
                const auto& left=list->mBuffers[0];const auto& right=list->mBuffers[1];
                const auto result=entered.deliver({left.mData,right.mData,left.mDataByteSize,right.mDataByteSize,frames});
                if(result.malformed)return kAudio_ParamError;
                if(result.disposition==SubmitBlock::drop)return kAudioUnitErr_CannotDoInCurrentContext;
                if(flags) {
                    if(result.disposition==SubmitBlock::silence)*flags|=kAudioUnitRenderAction_OutputIsSilence;
                    else *flags&=~kAudioUnitRenderAction_OutputIsSilence;
                }
                return noErr;
            });
    }
    AudioUnit unit_{};
    Token token_{};
    std::array<Watch,7> watches_{};
    std::array<AudioUnitPropertyID,3> props_{};
    std::size_t count_{},propsCount_{};
};
using CoreAudioOutput=Unit<CoreAudioSdk>;
}
#endif
