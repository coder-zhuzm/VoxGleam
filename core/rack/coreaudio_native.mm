#include "core/rack/coreaudio_native.hpp"
#include "core/rack/coreaudio_hal_block.hpp"

#import <AVFoundation/AVFoundation.h>
#include <CoreAudio/CoreAudio.h>
#include <CoreFoundation/CoreFoundation.h>
#include <dispatch/dispatch.h>
#include <sys/types.h>
#include <unistd.h>
#include <cstddef>
#include <cstring>
#include <optional>

namespace voxgleam::rack::core_audio {
namespace {
constexpr auto global=kAudioObjectPropertyScopeGlobal;
constexpr auto inScope=kAudioObjectPropertyScopeInput;
constexpr auto outScope=kAudioObjectPropertyScopeOutput;

constexpr AudioObjectPropertyAddress addr(AudioObjectPropertySelector s,AudioObjectPropertyScope scope=global) noexcept {
    return {s,scope,kAudioObjectPropertyElementMain};
}
template<class T> bool get(AudioObjectID id,AudioObjectPropertyAddress a,T& value) noexcept {
    UInt32 count=sizeof(T);
    return AudioObjectGetPropertyData(id,&a,0,nullptr,&count,&value)==noErr && count==sizeof(T);
}
bool permissionAlreadyGranted() noexcept {
    @autoreleasepool {
        id usage=[[NSBundle mainBundle] objectForInfoDictionaryKey:@"NSMicrophoneUsageDescription"];
        return [usage isKindOfClass:[NSString class]] && [(NSString*)usage length]>0 &&
            [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio]==AVAuthorizationStatusAuthorized;
    }
}
bool uidExact(AudioDeviceID id,std::string_view uid) noexcept {
    if (uid.empty() || uid.size()>1023 || uid.find('\0')!=uid.npos) return false;
    CFStringRef actual{};
    const bool read=get(id,addr(kAudioDevicePropertyDeviceUID),actual);
    const CFStringRef wanted=CFStringCreateWithBytes(kCFAllocatorDefault,
        reinterpret_cast<const UInt8*>(uid.data()),static_cast<CFIndex>(uid.size()),kCFStringEncodingUTF8,false);
    const bool same=read && actual && wanted && CFEqual(actual,wanted);
    if (actual) CFRelease(actual);
    if (wanted) CFRelease(wanted);
    return same;
}
bool exactStreamConfig(AudioDeviceID device,AudioObjectPropertyScope scope,const IoFormat& format) noexcept {
    constexpr unsigned limit=32;
    constexpr auto base=offsetof(AudioBufferList,mBuffers);
    const auto a=addr(kAudioDevicePropertyStreamConfiguration,scope);
    UInt32 count{};
    alignas(AudioBufferList) std::array<std::byte,base+limit*sizeof(AudioBuffer)> bytes{};
    if (AudioObjectGetPropertyDataSize(device,&a,0,nullptr,&count)!=noErr ||
        count<base || count>bytes.size()) return false;
    const auto allowed=count;
    if (AudioObjectGetPropertyData(device,&a,0,nullptr,&count,bytes.data())!=noErr ||
        count<base || count>allowed) return false;
    UInt32 n{};
    std::memcpy(&n,bytes.data(),sizeof(n));
    if (n!=lanes(format) || n>(count-base)/sizeof(AudioBuffer)) return false;
    for (UInt32 i=0;i<n;++i) {
        AudioBuffer b{};
        std::memcpy(&b,bytes.data()+base+i*sizeof(b),sizeof(b));
        if (b.mNumberChannels!=(format.layout==Layout::planarFloat32?1U:format.channels)) return false;
    }
    return true;
}
bool inspectOneStream(AudioDeviceID device,AudioObjectPropertyScope scope,unsigned rate,unsigned frames,
        AudioStreamID& stream,IoFormat& format) noexcept {
    AudioStreamBasicDescription asbd{};
    UInt32 active{};
    if (!get(device,addr(kAudioDevicePropertyStreams,scope),stream) || !stream ||
        !get(stream,addr(kAudioStreamPropertyIsActive),active) || !active ||
        !get(stream,addr(kAudioStreamPropertyVirtualFormat),asbd)) return false;
    const bool planar=asbd.mFormatFlags&kAudioFormatFlagIsNonInterleaved;
    const auto exactFlags=kAudioFormatFlagIsFloat|kAudioFormatFlagIsPacked|kAudioFormatFlagsNativeEndian|
        (planar?kAudioFormatFlagIsNonInterleaved:0U);
    if (asbd.mSampleRate!=rate || asbd.mFormatID!=kAudioFormatLinearPCM || asbd.mFormatFlags!=exactFlags ||
        asbd.mBitsPerChannel!=32 || asbd.mFramesPerPacket!=1 || !asbd.mChannelsPerFrame ||
        asbd.mChannelsPerFrame>32 || asbd.mReserved) return false;
    const auto bytes=sizeof(float)*(planar?1U:asbd.mChannelsPerFrame);
    if (asbd.mBytesPerFrame!=bytes || asbd.mBytesPerPacket!=bytes) return false;
    format={rate,frames,asbd.mChannelsPerFrame,planar?Layout::planarFloat32:Layout::interleavedFloat32,true};
    return exactStreamConfig(device,scope,format);
}
struct Inspected {
    Snapshot snap;
    AudioStreamID input{},output{};
};
Inspected inspect(const DuplexCandidate& expected) {
    Inspected result;
    auto& s=result.snap;
    s.catalog=readCatalog();
    if (revalidateExact(expected,s.catalog)!=BindResult::ready) return result;
    const auto id=expected.objectId;
    UInt32 alive{},transport{},period{},variable{},clockDomain{};
    Float64 nominal{};
    pid_t hog{};
    if (!uidExact(id,expected.uid) || !get(id,addr(kAudioDevicePropertyDeviceIsAlive),alive) || !alive ||
        !get(id,addr(kAudioDevicePropertyTransportType),transport) ||
        (transport!=kAudioDeviceTransportTypeBuiltIn && transport!=kAudioDeviceTransportTypeUSB) ||
        !get(id,addr(kAudioDevicePropertyNominalSampleRate),nominal) || nominal!=expected.rate ||
        !get(id,addr(kAudioDevicePropertyBufferFrameSize),period) || period!=expected.frames ||
        !get(id,addr(kAudioDevicePropertyUsesVariableBufferFrameSizes),variable) || variable ||
        !get(id,addr(kAudioDevicePropertyClockDomain),clockDomain) ||
        !get(id,addr(kAudioDevicePropertyHogMode),hog) ||
        (hog!=-1 && hog!=getpid())) return result;
    auto& f=s.device;
    if (!inspectOneStream(id,inScope,expected.rate,expected.frames,result.input,f.input) ||
        !inspectOneStream(id,outScope,expected.rate,expected.frames,result.output,f.output) ||
        result.input==result.output) return result;
    // A single bidirectional physical object is a candidate for a common
    // cycle, not an assertion of physical drift/clock accuracy or latency.
    f.binding=expected;
    f.transport=PhysicalTransport::physical;
    f.alive=true;
    f.fixedPeriod=true;
    f.singleDuplexPath=true;
    f.hasExistingMicPermission=permissionAlreadyGranted();
    return result;
}

template<std::size_t N>
bool describe(const AudioBufferList* native,std::array<HalBuffer,N>& desc) noexcept {
    if (!native || !native->mNumberBuffers || native->mNumberBuffers>N) return false;
    const auto* bytes=reinterpret_cast<const std::byte*>(native)+offsetof(AudioBufferList,mBuffers);
    for (UInt32 i=0;i<native->mNumberBuffers;++i) {
        AudioBuffer b{};
        std::memcpy(&b,bytes+i*sizeof(b),sizeof(b));
        desc[i]={b.mData,b.mDataByteSize,b.mNumberChannels};
    }
    return true;
}

struct Context final {
    Context(AudioDeviceID id,IoFormat in,IoFormat out,std::shared_ptr<CycleReceiver> r) noexcept
        : device(id),capture(in),playback(out),receiver(std::move(r)) {}
    ~Context()=default;
    AudioDeviceID const device;
    IoFormat const capture,playback;
    std::shared_ptr<CycleReceiver> const receiver; // held by each copied SDK block
    HalCallbackGate gate;
    struct Guard { HalCallbackGate& gate; ~Guard(){gate.leave();} };
    void changed(RouteFault why) noexcept {
        if (!gate.enter()) return;
        const Guard guard{gate};
        gate.shut();
        receiver->fault(why);
    }
    void process(const AudioBufferList* in,const AudioTimeStamp* inputTime,
                 AudioBufferList* out,const AudioTimeStamp* outputTime) noexcept {
        if (!gate.enter()) return; // Apple guarantees output starts zeroed
        const Guard guard{gate};
        std::array<HalBuffer,32> captures{};
        std::array<HalBuffer,2> playbacks{};
        if (!describe(in,captures) || !describe(out,playbacks)) {
            receiver->fault(RouteFault::changed);
            return; // leave malformed buffers alone
        }
        const bool haveTimes=inputTime && outputTime &&
            (inputTime->mFlags&kAudioTimeStampSampleTimeValid) && (outputTime->mFlags&kAudioTimeStampSampleTimeValid);
        const HalTimes ts=haveTimes?HalTimes{inputTime->mSampleTime,outputTime->mSampleTime,true}:HalTimes{};
        const auto result=deliverHalBlock(*receiver,device,capture,playback,
            std::span(captures).first(in->mNumberBuffers),
            std::span(playbacks).first(out->mNumberBuffers),ts);
        // A closing gate may win after the DSP's final check.
        if (result==Disposition::written && gate.isShut()) {
            for (UInt32 i=0;i<out->mNumberBuffers;++i)
                std::fill_n(static_cast<float*>(playbacks[i].data),playbacks[i].bytes/sizeof(float),0.f);
        }
    }
};

struct Watched { AudioObjectID object; AudioObjectPropertyAddress property; };
constinit std::atomic_bool processRegistration{false};

class NativeHal final : public DuplexHal {
public:
    ~NativeHal() override {
        if (active_) {
            // If HAL has not given a positive close receipt, its copied
            // callbacks retain only a disarmed Context. Leave the process
            // slot quarantined; a different instance cannot create I/O.
            active_->gate.shut();
        }
    }
    Snapshot read(const DuplexCandidate& d) noexcept override try {
        auto result=inspect(d);
        if (active_ && (result.input!=input_ || result.output!=output_ ||
            result.snap.device.binding!=expected_)) {
            active_->changed(RouteFault::changed);
            return {};
        }
        lastInput_=result.input; lastOutput_=result.output;
        lastFacts_=result.snap.device;
        return std::move(result.snap);
    } catch (...) { return {}; }

    Acquisition watch(std::uint32_t id,std::shared_ptr<CycleReceiver> receiver) noexcept override try {
        if (active_ || processRegistration.load(std::memory_order_acquire)) return Acquisition::busy;
        if (!receiver || !id || id!=lastFacts_.binding.objectId || !lastFacts_.hasExistingMicPermission)
            return Acquisition::rejected;
        auto next=std::make_shared<Context>(id,lastFacts_.input,lastFacts_.output,std::move(receiver));
        expected_=lastFacts_.binding; // all potential allocation before claiming the slot
        if (processRegistration.exchange(true,std::memory_order_acq_rel)) return Acquisition::busy;
        active_=std::move(next);
        input_=lastInput_; output_=lastOutput_;
        eventQueue_=dispatch_queue_create("org.voxgleam.coreaudio.events",DISPATCH_QUEUE_SERIAL);
        ioQueue_=dispatch_queue_create("org.voxgleam.coreaudio.io",DISPATCH_QUEUE_SERIAL);
        if (!eventQueue_ || !ioQueue_) return Acquisition::rejected;

        const auto ctx=active_;
        eventBlock_=^(UInt32 n,const AudioObjectPropertyAddress* changed) {
            auto why=RouteFault::changed;
            if (changed) for (UInt32 i=0;i<n;++i)
                if (changed[i].mSelector==kAudioDevicePropertyDeviceIsAlive) why=RouteFault::disconnected;
            ctx->changed(why);
        };
        const std::array checks{
            Watched{kAudioObjectSystemObject,addr(kAudioHardwarePropertyDevices)},
            Watched{id,addr(kAudioDevicePropertyDeviceIsAlive)},Watched{id,addr(kAudioDevicePropertyDeviceUID)},
            Watched{id,addr(kAudioDevicePropertyTransportType)},Watched{id,addr(kAudioDevicePropertyNominalSampleRate)},
            Watched{id,addr(kAudioDevicePropertyBufferFrameSize)},Watched{id,addr(kAudioDevicePropertyUsesVariableBufferFrameSizes)},
            Watched{id,addr(kAudioDevicePropertyClockDomain)},Watched{id,addr(kAudioDevicePropertyHogMode)},
            Watched{id,addr(kAudioDevicePropertyStreams,inScope)},Watched{id,addr(kAudioDevicePropertyStreams,outScope)},
            Watched{id,addr(kAudioDevicePropertyStreamConfiguration,inScope)},
            Watched{id,addr(kAudioDevicePropertyStreamConfiguration,outScope)},
            Watched{input_,addr(kAudioStreamPropertyVirtualFormat)},Watched{output_,addr(kAudioStreamPropertyVirtualFormat)},
            Watched{input_,addr(kAudioStreamPropertyIsActive)},Watched{output_,addr(kAudioStreamPropertyIsActive)}};
        static_assert(checks.size()+1<=32);
        for (const auto& watch:checks) if (!add(watch)) return Acquisition::rejected;
        const Watched overload{id,addr(kAudioDeviceProcessorOverload)};
        if (AudioObjectHasProperty(overload.object,&overload.property) && !add(overload)) return Acquisition::rejected;
        return Acquisition::ok;
    } catch (...) { return Acquisition::rejected; }

    Acquisition start(std::uint32_t id,const CycleReceiver& receiver) noexcept override {
        if (!owns(id,receiver) || proc_ || active_->gate.isShut() || !permissionAlreadyGranted() ||
            !uidExact(id,expected_.uid)) return Acquisition::rejected;
        const auto ctx=active_;
        const AudioDeviceIOBlock io=^(const AudioTimeStamp*,const AudioBufferList* input,
                const AudioTimeStamp* inputTime,AudioBufferList* output,const AudioTimeStamp* outputTime) {
            ctx->process(input,inputTime,output,outputTime);
        };
        if (AudioDeviceCreateIOProcIDWithBlock(&proc_,id,ioQueue_,io)!=noErr || !proc_) return Acquisition::rejected;
        // Never pass nullptr (Apple defines it as start or stop the hardware).
        if (!permissionAlreadyGranted() || !uidExact(id,expected_.uid)) return Acquisition::rejected;
        startAttempted_=true;
        return AudioDeviceStart(id,proc_)==noErr?Acquisition::ok:Acquisition::rejected;
    }

    CloseReceipt close(std::uint32_t id,const CycleReceiver& receiver) noexcept override {
        if (!owns(id,receiver)) return CloseReceipt::closedAndDrained; // never another registration
        active_->gate.shut();
        if (startAttempted_) {
            if (!proc_ || AudioDeviceStop(id,proc_)!=noErr) return CloseReceipt::failed;
            startAttempted_=false;
        }
        if (proc_) {
            if (AudioDeviceDestroyIOProcID(id,proc_)!=noErr) return CloseReceipt::failed;
            proc_=nullptr;
        }
        for (unsigned i=0;i<count_;++i) {
            const auto& reg=watches_[i];
            if (!reg.object) continue;
            if (AudioObjectRemovePropertyListenerBlock(reg.object,&reg.property,eventQueue_,eventBlock_)!=noErr)
                return CloseReceipt::failed;
            watches_[i].object=0;
        }
        if (ioQueue_) dispatch_sync(ioQueue_,^{});
        if (eventQueue_) dispatch_sync(eventQueue_,^{});
        // Some overload notifications can arrive via the device's I/O
        // context instead of the listener queue. Check their active lease too.
        if (!active_->gate.drained()) return CloseReceipt::unknown;
        eventBlock_=nullptr; eventQueue_=nullptr; ioQueue_=nullptr;
        active_.reset(); proc_=nullptr; count_=0; input_=0; output_=0;
        processRegistration.store(false,std::memory_order_release);
        return CloseReceipt::closedAndDrained;
    }
private:
    bool add(Watched watch) noexcept {
        if (count_>=watches_.size() ||
            AudioObjectAddPropertyListenerBlock(watch.object,&watch.property,eventQueue_,eventBlock_)!=noErr)
            return false;
        watches_[count_++]=watch;
        return true;
    }
    bool owns(std::uint32_t id,const CycleReceiver& receiver) const noexcept {
        return active_ && active_->device==id && active_->receiver.get()==&receiver;
    }
    DeviceFacts lastFacts_{};
    DuplexCandidate expected_{};
    AudioStreamID lastInput_{},lastOutput_{},input_{},output_{};
    std::shared_ptr<Context> active_;
    dispatch_queue_t eventQueue_{},ioQueue_{};
    AudioObjectPropertyListenerBlock eventBlock_{};
    AudioDeviceIOProcID proc_{};
    std::array<Watched,32> watches_{};
    unsigned count_{};
    bool startAttempted_{};
};

class MacImplementation final : public MacDuplexMonitor {
public:
    Id connect(const DuplexCandidate& d,unsigned mic,bool reviewed,Monitoring mode,DuplexMonitor::Time now) noexcept override {
        return monitor_.connect(d,mic,reviewed,mode,now);
    }
    StreamState service(DuplexMonitor::Time now) noexcept override { return monitor_.service(now); }
    bool publish(Id lease,CallbackControls c) noexcept override { return monitor_.publish(lease,c); }
    StreamState stop() noexcept override { return monitor_.stop(); }
    StreamState state() const noexcept override { return monitor_.state(); }
    std::optional<DuplexMonitor::Time> callbackEvidenceNotBefore() const noexcept override {
        return monitor_.callbackEvidenceNotBefore();
    }
    CoreAudioBackingPort& backingPort() noexcept override { return monitor_; }
private:
    NativeHal hal_;
    DuplexMonitor monitor_{hal_}; // destroy first, revoking before NativeHal
};
}
std::unique_ptr<MacDuplexMonitor> makeMacDuplexMonitor() noexcept try {
    return std::make_unique<MacImplementation>();
} catch (...) { return {}; }
}
