#include "core/recording/mac_raw_input.hpp"
#if defined(__APPLE__) && defined(VOXGLEAM_BUILD_MAC_RAW_INPUT) && VOXGLEAM_BUILD_MAC_RAW_INPUT
#import <AVFoundation/AVFoundation.h>
#import <AudioUnit/AudioUnit.h>
#import <CoreAudio/CoreAudio.h>
#import <Foundation/Foundation.h>
#import <dispatch/dispatch.h>

#include "core/rack/coreaudio_hal_block.hpp"
#if defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE
#include "core/recording/native_printed_vocal_destination.hpp"
#endif
#include <atomic>
#include <chrono>
#include <utility>

namespace voxgleam::recording::mac_raw {
namespace {
using Clock=std::chrono::steady_clock;
constexpr auto timeout=std::chrono::seconds(2);
constexpr auto inputScope=kAudioObjectPropertyScopeInput;
constexpr auto globalScope=kAudioObjectPropertyScopeGlobal;
constexpr AudioUnitElement captureBus=1, playbackBus=0;
constexpr UInt32 planarFlags=kAudioFormatFlagsNativeFloatPacked|kAudioFormatFlagIsNonInterleaved;
std::atomic<bool> slot{}; // one registration by this adapter per process

bool authorized() noexcept {
    @autoreleasepool {
        const id purpose=[[NSBundle mainBundle] objectForInfoDictionaryKey:@"NSMicrophoneUsageDescription"];
        return [purpose isKindOfClass:[NSString class]] && [(NSString*)purpose length]>0 &&
          [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio]==AVAuthorizationStatusAuthorized;
    }
}
constexpr AudioObjectPropertyAddress addr(AudioObjectPropertySelector which,
                                          AudioObjectPropertyScope scope=globalScope) noexcept {
    return {which,scope,kAudioObjectPropertyElementMain};
}
template<class T>
bool property(AudioObjectID object,AudioObjectPropertyAddress p,T& value) noexcept {
    UInt32 n=sizeof(T);
    return AudioObjectGetPropertyData(object,&p,0,nullptr,&n,&value)==noErr && n==sizeof(T);
}
constexpr auto inputSourceAddress=addr(kAudioDevicePropertyDataSource,inputScope);
std::optional<InputDataSource> readInputSource(AudioDeviceID device) noexcept {
    if (!AudioObjectHasProperty(device,&inputSourceAddress)) return InputDataSource{};
    UInt32 code{};
    if (!property(device,inputSourceAddress,code)) return {};
    return InputDataSource{true,code};
}
template<class T>
bool unitProperty(AudioUnit unit,AudioUnitPropertyID prop,AudioUnitScope scope,
                  AudioUnitElement element,T& value) noexcept {
    UInt32 n=sizeof(T);
    return AudioUnitGetProperty(unit,prop,scope,element,&value,&n)==noErr && n==sizeof(T);
}
template<class T>
bool setUnit(AudioUnit unit,AudioUnitPropertyID prop,AudioUnitScope scope,
             AudioUnitElement element,const T& value) noexcept {
    return AudioUnitSetProperty(unit,prop,scope,element,&value,sizeof(T))==noErr;
}

struct Format {
    Float64 rate{};
    UInt32 type{},flags{},bytesPerPacket{},framesPerPacket{},bytesPerFrame{},channels{},bits{};
    friend bool operator==(const Format&,const Format&)=default;
};
Format copy(const AudioStreamBasicDescription& a) noexcept {
    return {a.mSampleRate,a.mFormatID,a.mFormatFlags,a.mBytesPerPacket,a.mFramesPerPacket,
            a.mBytesPerFrame,a.mChannelsPerFrame,a.mBitsPerChannel};
}
struct Facts {
    AudioStreamID stream{};
    Format format;
    UInt32 period{}, transport{};
    InputDataSource source;
    friend bool operator==(const Facts&,const Facts&)=default;
    explicit operator bool() const noexcept {return stream!=kAudioObjectUnknown;}
};

bool exactUid(AudioDeviceID device,const std::string& uid) noexcept {
    if(uid.empty() || uid.size()>4096 || uid.find('\0')!=std::string::npos) return false;
    CFStringRef coreUid=nullptr;
    if(!property(device,addr(kAudioDevicePropertyDeviceUID),coreUid) || !coreUid) return false;
    const auto expected=CFStringCreateWithBytes(kCFAllocatorDefault,
        reinterpret_cast<const UInt8*>(uid.data()),CFIndex(uid.size()),kCFStringEncodingUTF8,false);
    bool same=false;
    if(expected && CFEqual(expected,coreUid)) {
        const auto p=addr(kAudioHardwarePropertyTranslateUIDToDevice);
        AudioDeviceID resolved{};
        UInt32 size=sizeof(resolved);
        same=AudioObjectGetPropertyData(kAudioObjectSystemObject,&p,sizeof(expected),&expected,
             &size,&resolved)==noErr && size==sizeof(resolved) && resolved==device;
    }
    if(expected) CFRelease(expected);
    CFRelease(coreUid);
    return same;
}
Facts inspect(const Selected& wanted) noexcept {
    const auto& input=wanted.input;
    if(!input.input || input.input>std::numeric_limits<AudioDeviceID>::max() ||
       !input.incarnation || !input.catalog || (input.rate!=44100 && input.rate!=48000) ||
       !input.channels || input.channels>32 || input.monoChannel>=input.channels || !authorized()) return {};
    const auto device=static_cast<AudioDeviceID>(input.input);
    Facts result;
    UInt32 alive{};
    AudioStreamBasicDescription a{};
    const auto streams=addr(kAudioDevicePropertyStreams,inputScope);
    UInt32 listBytes{};
    if(AudioObjectGetPropertyDataSize(device,&streams,0,nullptr,&listBytes)!=noErr ||
       listBytes!=sizeof(AudioStreamID)) return {};
    if(!exactUid(device,wanted.uid) || !property(device,addr(kAudioDevicePropertyDeviceIsAlive),alive) || !alive ||
       !property(device,addr(kAudioDevicePropertyTransportType),result.transport) ||
       !property(device,streams,result.stream) || !result.stream ||
       !property(device,addr(kAudioDevicePropertyBufferFrameSize),result.period) ||
       !property(result.stream,addr(kAudioStreamPropertyVirtualFormat),a)) return {};
    // Only known physical capture. No aggregate, virtual, network or other-app source.
    switch(result.transport) {
        case kAudioDeviceTransportTypeBuiltIn:
        case kAudioDeviceTransportTypeUSB:
        case kAudioDeviceTransportTypeBluetooth:
        case kAudioDeviceTransportTypeBluetoothLE: break;
        default: return {};
    }
    Float64 nominal{};
    result.format=copy(a);
    if(!result.period || result.period>StemTake::maxFrames ||
       !property(device,addr(kAudioDevicePropertyNominalSampleRate),nominal) ||
       nominal!=input.rate || a.mSampleRate!=nominal || a.mChannelsPerFrame!=input.channels ||
       a.mFormatID!=kAudioFormatLinearPCM || a.mFramesPerPacket!=1 ||
       !a.mBytesPerFrame || !a.mBitsPerChannel) return {};
    const auto source=readInputSource(device);
    if (!source || !exactUid(device,wanted.uid)) return {};
    result.source=*source;
    return result;
}
struct Callback {
    struct List { UInt32 mNumberBuffers{}; AudioBuffer mBuffers[32]; };
    static_assert(offsetof(List,mBuffers)==offsetof(AudioBufferList,mBuffers));
    Selected selected;
#if defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE
    // Keep DSP alive for exactly the lifetime of this HAL registration.
    std::unique_ptr<mac_printed_vocal::Processor> printedVocal;
    unsigned printedPeriod{};
#endif
    raw::Take take;
    raw::Id epoch{};
    AudioUnit unit{};
    voxgleam::rack::core_audio::HalCallbackGate gate;
    InputSourceWatch inputSource;
    std::atomic<std::uint64_t> callbacks{};
    std::array<std::array<float,StemTake::maxFrames>,32> storage;
    List data{};
    std::atomic_flag rendering{};
    struct Leave { Callback& owner; ~Leave(){owner.rendering.clear(std::memory_order_release);} };
    struct Unpin { Callback& owner; ~Unpin(){owner.gate.leave();} };

    static OSStatus capture(void* context,AudioUnitRenderActionFlags* renderFlags,const AudioTimeStamp* at,
                             UInt32 bus,UInt32 frames,AudioBufferList*) noexcept {
        auto& s=*static_cast<Callback*>(context);
        if(!s.gate.enter()) return noErr;
        const Unpin pin{s};
        if(s.rendering.test_and_set(std::memory_order_acq_rel)) {
            s.take.revoke(s.epoch);
            return noErr;
        }
        const Leave unlock{s};
        const auto p=s.take.phase(s.epoch);
        if(p!=raw::Phase::capturing && p!=raw::Phase::stopping) return noErr;
        if(bus!=captureBus || !at || !renderFlags || !frames || frames>StemTake::maxFrames) {
            s.take.revoke(s.epoch);
            return noErr;
        }
#if defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE
        if (s.printedVocal && frames!=s.printedPeriod) {
            s.take.revoke(s.epoch); // changed callback size: do not guess a pair window
            return noErr;
        }
#endif
        const auto channels=s.selected.input.channels;
        s.data.mNumberBuffers=channels;
        for(unsigned i=0;i<channels;++i)
            s.data.mBuffers[i]={1,static_cast<UInt32>(frames*sizeof(float)),s.storage[i].data()};
        if(AudioUnitRender(s.unit,renderFlags,at,bus,frames,
                           reinterpret_cast<AudioBufferList*>(&s.data))!=noErr ||
           s.data.mNumberBuffers!=channels) {
            s.take.revoke(s.epoch);
            return noErr;
        }
        std::array<Lane,32> own{};
        for(unsigned i=0;i<channels;++i) {
            const auto& b=s.data.mBuffers[i];
            if(b.mData!=s.storage[i].data()) {
                s.take.revoke(s.epoch);
                return noErr;
            }
            // Render may explicitly declare silence instead of overwriting
            // the capture buffer. Never expose samples from the previous block.
            if(*renderFlags&kAudioUnitRenderAction_OutputIsSilence)
                std::fill_n(s.storage[i].data(),frames,0.f);
            own[i]={b.mData,b.mDataByteSize,b.mNumberChannels};
        }
        const auto feed=deliver(s.take,s.epoch,s.selected.input,std::span(own).first(channels),frames,
                                at->mSampleTime,(at->mFlags&kAudioTimeStampSampleTimeValid)!=0);
        if(feed==raw::Feed::queued || feed==raw::Feed::stopBoundary)
            s.callbacks.fetch_add(1,std::memory_order_relaxed);
        return noErr;
    }
};
struct Watched {AudioObjectID object; AudioObjectPropertyAddress property;};
} // namespace

struct Recorder::Native {
    std::shared_ptr<Callback> cb;
    Facts wanted{};
    std::array<Watched,12> watches{};
    unsigned count{};
    bool initialized{}, startAttempted{};
    dispatch_queue_t events{};
    AudioObjectPropertyListenerBlock listener{},sourceListener{};
    bool sourceRegistered{};
    std::optional<Recorder::Completed> finished;
    std::shared_ptr<native_raw_identity::Writer> writer;
#if defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE
    mac_printed_vocal::DrainWorker printedDrainer;
    std::shared_ptr<native_printed_vocal_destination::Writer> pairWriter;
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
    std::optional<mac_linked_catalog::Armed> linkedPending;
#endif
#if defined(VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE) && VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE
    std::optional<mac_capture::ScopedLongWetArchive::Bound> longPending;
#endif
#endif
    Clock::time_point progress{};
    std::uint64_t seen{};

    bool readBack() const noexcept {
        UInt32 input{},output{};
        AudioDeviceID device{};
        AudioStreamBasicDescription client{},physical{};
        const auto& self=*cb;
        const auto shape=self.selected.input;
        return unitProperty(self.unit,kAudioOutputUnitProperty_EnableIO,kAudioUnitScope_Input,captureBus,input) &&
             input==1 && unitProperty(self.unit,kAudioOutputUnitProperty_EnableIO,kAudioUnitScope_Output,playbackBus,output) &&
             output==0 && unitProperty(self.unit,kAudioOutputUnitProperty_CurrentDevice,kAudioUnitScope_Global,0,device) &&
             device==shape.input && unitProperty(self.unit,kAudioUnitProperty_StreamFormat,kAudioUnitScope_Input,
             captureBus,physical) && copy(physical)==wanted.format &&
             unitProperty(self.unit,kAudioUnitProperty_StreamFormat,kAudioUnitScope_Output,
             captureBus,client) && copy(client)==Format{double(shape.rate),kAudioFormatLinearPCM,
                                                        planarFlags,4,1,4,shape.channels,32};
    }
    bool watchInputSource(AudioDeviceID device) noexcept {
        if (!wanted.source.known) return true;
        const auto target=cb;
        sourceListener=^(UInt32,const AudioObjectPropertyAddress*) {
            target->inputSource.changed(target->take,target->epoch);
        };
        // HAL directly calls the block when its dispatch queue is null.
        // The callback only atomically revokes this registration's take.
        if (AudioObjectAddPropertyListenerBlock(device,&inputSourceAddress,nullptr,sourceListener)!=noErr) {
            sourceListener=nullptr;
            return false;
        }
        sourceRegistered=true;
        return true;
    }
    bool configure() noexcept {
        auto& s=*cb;
        const auto d=static_cast<AudioDeviceID>(s.selected.input.input);
        if (!watchInputSource(d) || inspect(s.selected)!=wanted ||
            s.take.phase(s.epoch)!=raw::Phase::opening) return false;
        const AudioComponentDescription desc{kAudioUnitType_Output,kAudioUnitSubType_HALOutput,
                                             kAudioUnitManufacturer_Apple,0,0};
        const auto component=AudioComponentFindNext(nullptr,&desc);
        if(!component || AudioComponentInstanceNew(component,&s.unit)!=noErr || !s.unit) return false;
        const UInt32 no=0,yes=1,limit=StemTake::maxFrames;
        // Disable playback FIRST, then permit only named input bus. No start
        // (even briefly) if either setting/identity cannot be verified.
        if(!setUnit(s.unit,kAudioOutputUnitProperty_EnableIO,kAudioUnitScope_Output,playbackBus,no) ||
           !setUnit(s.unit,kAudioOutputUnitProperty_EnableIO,kAudioUnitScope_Input,captureBus,yes) ||
           !setUnit(s.unit,kAudioOutputUnitProperty_CurrentDevice,kAudioUnitScope_Global,0,d) ||
           !setUnit(s.unit,kAudioUnitProperty_MaximumFramesPerSlice,kAudioUnitScope_Global,0,limit)) return false;
        const AudioStreamBasicDescription input{double(s.selected.input.rate),kAudioFormatLinearPCM,
             planarFlags,4,1,4,s.selected.input.channels,32,0};
        const AURenderCallbackStruct hook{&Callback::capture,&s};
        if(!setUnit(s.unit,kAudioUnitProperty_StreamFormat,kAudioUnitScope_Output,captureBus,input) ||
           !setUnit(s.unit,kAudioOutputUnitProperty_SetInputCallback,kAudioUnitScope_Global,0,hook) ||
           !readBack()) return false;
        const auto target=cb;
        events=dispatch_queue_create("org.voxgleam.mac-raw.events",DISPATCH_QUEUE_SERIAL);
        if(!events) return false;
        listener=^(UInt32,const AudioObjectPropertyAddress*) {target->take.revoke(target->epoch);};
        const std::array check{
             Watched{kAudioObjectSystemObject,addr(kAudioHardwarePropertyDevices)},
             Watched{d,addr(kAudioDevicePropertyDeviceIsAlive)}, Watched{d,addr(kAudioDevicePropertyDeviceUID)},
             Watched{d,addr(kAudioDevicePropertyTransportType)}, Watched{d,addr(kAudioDevicePropertyNominalSampleRate)},
             Watched{d,addr(kAudioDevicePropertyBufferFrameSize)}, Watched{d,addr(kAudioDevicePropertyStreams,inputScope)},
             Watched{wanted.stream,addr(kAudioStreamPropertyVirtualFormat)}};
        for(const auto& item:check) if(!watch(item)) return false;
        const Watched overload{d,addr(kAudioDeviceProcessorOverload)};
        if(AudioObjectHasProperty(overload.object,&overload.property) && !watch(overload)) return false;
        if(inspect(s.selected)!=wanted || AudioUnitInitialize(s.unit)!=noErr) return false;
        initialized=true;
        return readBack() && inspect(s.selected)==wanted;
    }
    bool watch(Watched item) noexcept {
        if(count>=watches.size() ||
           AudioObjectAddPropertyListenerBlock(item.object,&item.property,events,listener)!=noErr) return false;
        watches[count++]=item;
        return true;
    }
    bool finish() noexcept {
        if(!cb) return true;
        auto& s=*cb;
        s.gate.shut();
#if defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE
        printedDrainer.requestStop(); // also on an uncertain native close
#endif
        const auto uncertain=[&]() noexcept {s.take.revoke(s.epoch); return false;};
        if(startAttempted) {
            if(!s.unit || AudioOutputUnitStop(s.unit)!=noErr) return uncertain();
            startAttempted=false;
        }
        // Nothing can enter past the shut gate. Let any prior render finish
        // before clearing its unit or changing the callback storage.
        if(!s.gate.drained()) return uncertain();
        if(initialized) {
            if(AudioUnitUninitialize(s.unit)!=noErr) return uncertain();
            initialized=false;
        }
        if(s.unit) {
            if(AudioComponentInstanceDispose(s.unit)!=noErr) return uncertain();
            s.unit=nullptr;
        }
        for(unsigned i=0;i<count;++i) {
            auto& item=watches[i];
            if(!item.object) continue;
            if(AudioObjectRemovePropertyListenerBlock(item.object,&item.property,events,listener)!=noErr) return uncertain();
            item.object=0;
        }
        if(events) dispatch_sync(events,^{});
        if(!s.gate.drained()) return uncertain();

        // Keep the input-source listener live through AU stop/disposal and
        // the regular HAL event queue drain. Recheck both sides of removing
        // it. Listener errors or an entered callback keep this exact lease
        // quarantined and prevent an already sealed take from publishing.
        const auto d=static_cast<AudioDeviceID>(s.selected.input.input);
        s.inputSource.recheck(s.take,s.epoch,wanted.source,readInputSource(d));
        if(sourceRegistered) {
            if(AudioObjectRemovePropertyListenerBlock(d,&inputSourceAddress,nullptr,sourceListener)!=noErr)
                return uncertain();
            sourceRegistered=false;
        }
        if(!s.inputSource.drain()) return uncertain();
        if(inspect(s.selected)!=wanted) s.take.revoke(s.epoch);
#if defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE
        if (!printedDrainer.join()) return uncertain();
#endif
        const auto closed=s.take.close(s.epoch,raw::Drain::closedAndDrained);
        if(closed) {
            finished.emplace(Recorder::Completed{*closed,{}});
            if(writer && closed->lease==s.epoch && closed->completion==raw::Phase::sealed &&
               closed->writer.status==TakeStatus::published && closed->writer.frames) {
                if(auto identity=writer->takeEvidence()) finished->identity.emplace(std::move(*identity));
            }
#if defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE
            if(pairWriter && closed->lease==s.epoch) {
#if defined(VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE) && VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE
                if(longPending) finished->wetArchive=longPending->finish(*closed);
#endif
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
                if(linkedPending) {
                    if(auto transfer=std::move(*linkedPending).seal(*closed,raw::Drain::closedAndDrained))
                        finished->linkedCatalog.emplace(std::move(*transfer));
                }
#endif
                if(auto evidence=pairWriter->takeEvidence(*closed)) finished->vocalPair.emplace(std::move(*evidence));
            }
#endif
        }
        writer.reset();
#if defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE
        pairWriter.reset();
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
        linkedPending.reset();
#endif
#if defined(VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE) && VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE
        longPending.reset();
#endif
#endif
        listener=nullptr; sourceListener=nullptr; events=nullptr; count=0;
        cb.reset();
        slot.store(false,std::memory_order_release);
        return true;
    }
};

Recorder::Recorder():native_(std::make_unique<Native>()) {}
Recorder::~Recorder() {
    cancel();
    if(!native_->finish()) (void)native_.release(); // uncertain native lifetime: keep disarmed refcon + process slot
}
Recorder::Start Recorder::start(const Selected& selected,const std::filesystem::path& dest,
                                bool explicitClick,bool ownsTransport,
                                std::optional<native_raw_identity::FolderGrant> reviewedPrivateFolder
#if defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE
                                ,std::optional<mac_printed_vocal::Settings> printed
#endif
#if defined(VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE) && VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE
                                ,mac_capture::Opening archiveKey,raw::Id archiveIntent
#endif
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
                                ,std::optional<mac_linked_catalog::Context> linkedCatalog
#endif
                                ) noexcept try {
    auto& n=*native_;
    if(n.cb || n.finished || slot.load(std::memory_order_acquire)) return Start::busy;
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
    if(linkedCatalog && (!explicitClick || !ownsTransport || !printed || !reviewedPrivateFolder ||
       !reviewedPrivateFolder->explicitlyChosen || !linkedCatalog->current() ||
       !mac_linked_catalog::sameApfsVolume(reviewedPrivateFolder->directory,linkedCatalog->volume)))
        return Start::badDestination;
#endif
    const auto facts=explicitClick&&ownsTransport?inspect(selected):Facts{};
    if(!facts) return Start::unavailable;
    auto ctx=std::make_shared<Callback>();
    ctx->selected=selected;
#if defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE
    std::shared_ptr<native_printed_vocal_destination::Writer> pair;
    if (printed) {
        if (!reviewedPrivateFolder) return Start::badDestination;
        if (!mac_printed_vocal::acceptablePeriod(selected.input.rate,facts.period)) return Start::unavailable;
        ctx->printedPeriod=facts.period;
        ctx->printedVocal=std::make_unique<mac_printed_vocal::Processor>();
        if (!ctx->printedVocal->prepare(selected.input.rate,*printed)) return Start::unavailable;
        pair=native_printed_vocal_destination::Writer::begin(*reviewedPrivateFolder,dest,selected.input.rate);
        if (!pair) return Start::badDestination;
    }
#endif
    const raw::Observation observed{selected.input,true,true,true};
    ctx->epoch=ctx->take.reserve(selected.input,observed,true);
    if(!ctx->epoch) return Start::unavailable;
    if(slot.exchange(true,std::memory_order_acq_rel)) return Start::busy;
    n.cb=ctx; n.wanted=facts; n.seen=0;
    const auto fail=[&](Start reason) {
        ctx->take.revoke(ctx->epoch);
        if(!n.finish()) return Start::failedOrQuarantined;
        return reason;
    };
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
    if(linkedCatalog) {
        auto pending=mac_linked_catalog::Armed::bind(std::move(*linkedCatalog),ctx->epoch,pair);
        if(!pending) return fail(Start::badDestination);
        n.linkedPending.emplace(std::move(*pending));
    }
#endif
    if(!n.configure() || !authorized()) return fail(Start::failedOrQuarantined);
    if(!ctx->take.prepared(ctx->epoch,observed)) return fail(Start::failedOrQuarantined);
#if defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE
    if (printed) {
#if defined(VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE) && VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE
        if(archiveKey) n.longPending=mac_capture::ScopedLongWetArchive::Bound::bind(
            std::move(archiveKey),archiveIntent,ctx->epoch,pair);
#endif
        if (!ctx->take.startPrinted(ctx->epoch,dest,observed,ctx->printedVocal->binding(),pair))
            return fail(Start::badDestination);
        n.pairWriter=std::move(pair); // keep this exact pair through close/reset of StemTake
        if (!n.printedDrainer.start(ctx->take,ctx->epoch)) return fail(Start::failedOrQuarantined);
    } else
#endif
    {
        if(reviewedPrivateFolder) {
            n.writer=native_raw_identity::Writer::begin(*reviewedPrivateFolder,dest,selected.input.rate);
            if(!n.writer) return fail(Start::badDestination);
        }
        if(!ctx->take.start(ctx->epoch,dest,observed,n.writer)) return fail(Start::badDestination);
    }
    if(inspect(selected)!=facts || !n.readBack() || ctx->take.phase(ctx->epoch)!=raw::Phase::capturing)
        return fail(Start::failedOrQuarantined);
    n.startAttempted=true;
    n.progress=Clock::now();
    if(AudioOutputUnitStart(ctx->unit)!=noErr || inspect(selected)!=facts ||
       ctx->take.phase(ctx->epoch)!=raw::Phase::capturing)
        return fail(Start::failedOrQuarantined);
    return Start::started;
} catch(...) {
    cancel();
    return Start::failedOrQuarantined;
}
bool Recorder::stop() noexcept {
    auto& n=*native_;
    if(!n.cb || !n.cb->take.stop(n.cb->epoch)) return false;
    n.progress=Clock::now();
    return true;
}
void Recorder::cancel() noexcept {
    if(auto& n=*native_;n.cb) {
        n.cb->take.revoke(n.cb->epoch);
        (void)n.finish();
    }
}
void Recorder::service() noexcept {
    auto& n=*native_;
    if(!n.cb) return;
    auto& s=*n.cb;
    const auto now=Clock::now();
    if(inspect(s.selected)!=n.wanted) s.take.revoke(s.epoch);
    const auto ticks=s.callbacks.load(std::memory_order_relaxed);
    if(n.seen!=ticks) {n.seen=ticks; n.progress=now;}
    auto p=s.take.phase(s.epoch);
    if((p==raw::Phase::capturing || p==raw::Phase::stopping) && now-n.progress>=timeout)
        s.take.revoke(s.epoch);
#if defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE
    if (!s.printedVocal)
#endif
        s.take.service(s.epoch);
    p=s.take.phase(s.epoch);
    if(p!=raw::Phase::capturing && p!=raw::Phase::stopping) (void)n.finish();
}
raw::Phase Recorder::phase() const noexcept {
    return native_->cb?native_->cb->take.phase(native_->cb->epoch):raw::Phase::idle;
}
std::optional<Recorder::Completed> Recorder::takeFinishedWithIdentity() noexcept {
    auto result=std::move(native_->finished);
    native_->finished.reset();
    return result;
}
std::optional<raw::Finished> Recorder::takeFinished() noexcept {
    const auto result=takeFinishedWithIdentity();
    return result?std::optional{result->finished}:std::nullopt;
}
} // namespace voxgleam::recording::mac_raw
#endif
