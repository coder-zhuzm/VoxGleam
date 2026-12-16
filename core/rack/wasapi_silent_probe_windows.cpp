#include "wasapi_silent_probe.hpp"

#if defined(_WIN32) && defined(VOXGLEAM_ENABLE_WASAPI_SILENT_PROBE)
#include "wasapi_format_windows.hpp"
#include <objbase.h>
#include <new>

#if defined(VOXGLEAM_ENABLE_WASAPI_MONITOR_LAB) && defined(VOXGLEAM_ENABLE_WASAPI_RENDER_SHADOW)
#include "wasapi_monitor_lab.hpp"
#include "wasapi_backing_lane.hpp"
#include "wasapi_render_owner_windows.hpp"
#define VOXGLEAM_WASAPI_LAB_COMPILED 1

namespace voxgleam::rack::wasapi::candidate {
// Only exists beside the exact native client acquisition. Never returns or
// borrows PCM; copies to this worker's current native render packet once.
class NativeLabTransfer final {
public:
    static Verdict copy(Owner& owner,Ticket ticket,const Observation& current,
                        BYTE* packet,unsigned frames) noexcept {
        const auto decision=owner.takeForFinal(ticket,current);
        if(decision==Verdict::shadowCandidate) {
            if(!packet || frames!=owner.policy_.fifo.renderFrames) {
                owner.nativeFault(ticket.epoch,Verdict::driverFault);
                return Verdict::driverFault;
            }
            for(std::size_t i=0;i<frames;++i) {
                const float stereo[]{owner.left_[i],owner.right_[i]};
                std::memcpy(packet+i*sizeof(stereo),stereo,sizeof(stereo));
            }
        }
        if(decision!=Verdict::stale) owner.discardCandidate();
        return decision;
    }
};
} // namespace voxgleam::rack::wasapi::candidate
#endif

namespace voxgleam::rack::wasapi {
namespace {
namespace ac=async_clock;
template<class T> struct Release { void operator()(T* p) const noexcept { if(p) p->Release(); } };
template<class T> using Com=std::unique_ptr<T,Release<T>>;
struct Free { void operator()(void* p) const noexcept { CoTaskMemFree(p); } };
template<class T> using Alloc=std::unique_ptr<T,Free>;
struct EventClose { void operator()(void* h) const noexcept { if(h) CloseHandle(h); } };
using Event=std::unique_ptr<void,EventClose>;
struct Apartment {
    HRESULT result=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    ~Apartment() { if(SUCCEEDED(result)) CoUninitialize(); }
};

// Serialize owner entry across callers. Failure to observe a positive native
// close is sticky for this process; no caller can construct a second adapter
// and acquire replacement endpoints after an uncertain stop.
enum class Entry { idle, held, sealed };
std::atomic<Entry> entry{Entry::idle};
struct RunGuard {
    bool safe=true;
    ~RunGuard() { entry.store(safe?Entry::idle:Entry::sealed,std::memory_order_release); }
};
struct WindowsLeg {
    Event event;
    Com<IMMDevice> endpoint;
    Com<IAudioClient3> client;
    Com<IAudioCaptureClient> capture;
    Com<IAudioRenderClient> render;
    Com<IAudioClock> clock;
    UINT32 size{};
    bool initialized{},packetOutstanding{};
    // Reverse destruction order: service interfaces, stream, device, event.

    [[nodiscard]] HRESULT close() noexcept {
        HRESULT result=S_OK;
        if(initialized) {
            const auto stop=client->Stop();
            // S_FALSE is documented as already stopped. Do not accept other
            // statuses, nor try Reset on an endpoint we couldn't stop.
            if(stop!=S_OK && stop!=S_FALSE) result=stop;
            else {
                const auto reset=client->Reset();
                if(reset!=S_OK && reset!=S_FALSE) result=reset;
            }
        }
        // A failed ReleaseBuffer is not a verified drain, even if a
        // subsequent COM release seems to dispose of the stream.
        if(packetOutstanding && result==S_OK) result=E_UNEXPECTED;
        clock.reset(); render.reset(); capture.reset(); client.reset();
        endpoint.reset(); event.reset();
        initialized=false;
        return result;
    }
};

[[nodiscard]] HRESULT lastError() noexcept {
    const auto e=GetLastError();
    return e?HRESULT_FROM_WIN32(e):E_FAIL;
}
template<class T> HRESULT service(IAudioClient3& c,Com<T>& out) noexcept {
    void* p{};
    const auto hr=c.GetService(__uuidof(T),&p);
    out.reset(static_cast<T*>(p));
    return hr==S_OK&&!out?E_UNEXPECTED:hr;
}
[[nodiscard]] bool sameId(const wchar_t* text,std::wstring_view id) noexcept {
    if(!text || id.empty()) return false;
    for(const auto c:id) if(*text++!=c) return false;
    return *text==L'\0';
}
[[nodiscard]] bool sameFormat(const WAVEFORMATEX* w,const EngineSnapshot& e) noexcept {
    if(!w) return false;
    const auto f=inspect_detail::normalize(*w);
    return f && f->rate==e.rate && f->channels==e.channels && f->mask==e.channelMask;
}

// No fallback share mode, conversion flags, default endpoint, loopback,
// mute/gain writes, global setting toggles, or native callbacks. This copies the
// exact same validation rules used by the read-only preflight into acquisition.
[[nodiscard]] HRESULT init(WindowsLeg& leg,IMMDeviceEnumerator& devices,
    const MetadataBinding& bound,Flow flow,const EngineSnapshot& expected,
    const std::stop_token& stop) {
    const auto effective=[&] {
        return flow==Flow::capture?bound.captureIdForNativeBinding():bound.playbackIdForNativeBinding();
    };
    const auto exact=effective();
    if(stop.stop_requested() || exact.empty()) return E_ABORT;
    IMMDevice* device{};
    const std::wstring id(exact);
    auto hr=devices.GetDevice(id.c_str(),&device);
    leg.endpoint.reset(device);
    if(hr!=S_OK || !leg.endpoint) return hr==S_OK?E_UNEXPECTED:hr;
    LPWSTR rawId{};
    hr=device->GetId(&rawId);
    Alloc<wchar_t> observed(rawId);
    if(hr!=S_OK || !sameId(observed.get(),exact)) return hr==S_OK?E_ABORT:hr;
    DWORD state{};
    hr=device->GetState(&state);
    if(hr!=S_OK || state!=DEVICE_STATE_ACTIVE) return hr==S_OK?AUDCLNT_E_DEVICE_INVALIDATED:hr;
    void* raw{};
    hr=device->QueryInterface(__uuidof(IMMEndpoint),&raw);
    Com<IMMEndpoint> ep(static_cast<IMMEndpoint*>(raw));
    if(hr!=S_OK || !ep) return hr==S_OK?E_UNEXPECTED:hr;
    EDataFlow role{};
    hr=ep->GetDataFlow(&role);
    if(hr!=S_OK || role!=(flow==Flow::capture?eCapture:eRender)) return hr==S_OK?E_ABORT:hr;
    if(stop.stop_requested() || effective()!=exact) return E_ABORT;
    raw=nullptr;
    hr=device->Activate(__uuidof(IAudioClient),CLSCTX_ALL,nullptr,&raw);
    Com<IAudioClient> audio(static_cast<IAudioClient*>(raw));
    if(hr!=S_OK || !audio) return hr==S_OK?E_UNEXPECTED:hr;
    raw=nullptr;
    hr=audio->QueryInterface(__uuidof(IAudioClient3),&raw);
    leg.client.reset(static_cast<IAudioClient3*>(raw));
    if(hr!=S_OK || !leg.client) return hr==S_OK?E_UNEXPECTED:hr;
    WAVEFORMATEX* mix{};
    hr=audio->GetMixFormat(&mix);
    Alloc<WAVEFORMATEX> format(mix);
    if(hr!=S_OK || !sameFormat(mix,expected)) return hr==S_OK?AUDCLNT_E_UNSUPPORTED_FORMAT:hr;
    WAVEFORMATEX* current{};
    UINT32 period{};
    hr=leg.client->GetCurrentSharedModeEnginePeriod(&current,&period);
    Alloc<WAVEFORMATEX> currentFormat(current);
    if(hr!=S_OK || period!=expected.frames || !sameFormat(current,expected))
        return hr==S_OK?AUDCLNT_E_UNSUPPORTED_FORMAT:hr;
    WAVEFORMATEX* closest{};
    hr=audio->IsFormatSupported(AUDCLNT_SHAREMODE_SHARED,mix,&closest);
    Alloc<WAVEFORMATEX> suggestion(closest);
    if(hr!=S_OK || closest) return FAILED(hr)?hr:AUDCLNT_E_UNSUPPORTED_FORMAT;
    if(stop.stop_requested() || effective()!=exact) return E_ABORT;
    // Ask for the exact engine format, not a conversion or a period
    // fallback. A concurrent lock on the format/period aborts initialization.
    const AudioClientProperties properties{sizeof(AudioClientProperties),FALSE,AudioCategory_Other,
                                           AUDCLNT_STREAMOPTIONS_MATCH_FORMAT};
    hr=leg.client->SetClientProperties(&properties);
    if(hr!=S_OK) return hr;
    if(stop.stop_requested() || effective()!=exact) return E_ABORT;
    leg.event.reset(CreateEventW(nullptr,FALSE,FALSE,nullptr));
    if(!leg.event) return lastError();
    hr=leg.client->InitializeSharedAudioStream(AUDCLNT_STREAMFLAGS_EVENTCALLBACK,expected.frames,mix,nullptr);
    leg.initialized=SUCCEEDED(hr);
    if(hr!=S_OK) return hr;
    hr=leg.client->SetEventHandle(leg.event.get());
    if(hr!=S_OK) return hr;
    hr=leg.client->GetBufferSize(&leg.size);
    if(hr!=S_OK || !leg.size || leg.size>ac::Bridge::capacity ||
        (flow==Flow::playback && leg.size<expected.frames) ||
        (flow==Flow::capture && leg.size>ac::Bridge::maxPacket))
        return hr==S_OK?AUDCLNT_E_BUFFER_SIZE_ERROR:hr;
    current=nullptr;
    hr=leg.client->GetCurrentSharedModeEnginePeriod(&current,&period);
    currentFormat.reset(current);
    if(hr!=S_OK || period!=expected.frames || !sameFormat(current,expected))
        return hr==S_OK?AUDCLNT_E_UNSUPPORTED_FORMAT:hr;
    if(flow==Flow::capture) return service(*leg.client,leg.capture);
    hr=service(*leg.client,leg.render);
    return hr==S_OK?service(*leg.client,leg.clock):hr;
}

struct Result {
    ProbeEnd end{ProbeEnd::elapsed};
    HRESULT hr{S_OK};
    [[nodiscard]] bool ok() const noexcept { return end==ProbeEnd::elapsed; }
};
constexpr Result native(HRESULT hr) noexcept { return {ProbeEnd::nativeFault,hr}; }
constexpr Result clockFail(HRESULT hr=S_OK) noexcept { return {ProbeEnd::invalidClock,hr}; }
constexpr std::uint64_t epoch=1;
using Lane=std::array<float,ac::Bridge::maxPacket>;
struct Runtime {
    alignas(ac::Bridge) std::array<std::byte,sizeof(ac::Bridge)> privateStorage{};
    ac::Bridge& bridge=*::new (privateStorage.data()) ac::Bridge{};
    Runtime()=default;
    Runtime(const Runtime&)=delete;
    Runtime& operator=(const Runtime&)=delete;
    Lane cap{},discardL{},discardR{};
    std::uint64_t lastCaptureQpc{};
    std::uint64_t lastPlayQpc{},lastPlayPosition{},lastAdvancingTick{};
    std::uint64_t freq{};
    bool playAdvancing{};
    std::uint64_t submitted{};
    ~Runtime() {
        std::destroy_at(&bridge);
        SecureZeroMemory(privateStorage.data(),privateStorage.size());
        SecureZeroMemory(cap.data(),sizeof cap);
        SecureZeroMemory(discardL.data(),sizeof discardL);
        SecureZeroMemory(discardR.data(),sizeof discardR);
    }
};

struct LabContext;
#ifdef VOXGLEAM_WASAPI_LAB_COMPILED
namespace labwin=candidate::windows;
// Serialized by the existing probe admission (Entry) and written only when
// that admission is about to seal. Preserve the failed-close lane to exit.
std::shared_ptr<backing::Lane> quarantinedBacking;
struct LabContext {
    candidate::Owner owner;
    labwin::PairRead current;
    labwin::Authorizations review;
    std::mutex& submit;
    candidate::Report witness{};
    std::shared_ptr<backing::Lane> backingLane;
    bool backingBound{};
    std::uint64_t framesCommittedWithoutSilence{};
    LabContext(labwin::Authorizations approval,std::mutex& gate,std::shared_ptr<backing::Lane> source) noexcept
        :review(approval),submit(gate),backingLane(std::move(source)) {}
};
#endif

// Only call while the worker remains sole owner. The capture packet position
// is in stream frames; actual timestamps from the packet are mandatory.
// Balance each successful GetBuffer with ReleaseBuffer before returning.
[[nodiscard]] Result collect(WindowsLeg& capture,const EngineSnapshot& f,
    unsigned channel,Runtime& rt,const MetadataBinding& bound,const std::stop_token& stop,
    LabContext* lab=nullptr) noexcept {
#ifndef VOXGLEAM_WASAPI_LAB_COMPILED
    (void)lab;
#endif
    for(unsigned packets=0;packets<16;++packets) {
        if(stop.stop_requested()) return {ProbeEnd::cancelled};
        if(bound.captureIdForNativeBinding().empty() || bound.playbackIdForNativeBinding().empty())
            return {ProbeEnd::staleSelection};
        UINT32 next{};
        auto hr=capture.capture->GetNextPacketSize(&next);
        if(hr!=S_OK) return native(hr);
        if(!next) return {};
        if(next>capture.size || next>ac::Bridge::maxPacket) return {ProbeEnd::invalidPacket};
        BYTE* data{};
        UINT32 frames{};
        DWORD flags{};
        UINT64 device{},qpc{};
        hr=capture.capture->GetBuffer(&data,&frames,&flags,&device,&qpc);
        if(hr==AUDCLNT_S_BUFFER_EMPTY) return {};
        if(hr!=S_OK) return native(hr);
        capture.packetOutstanding=true;
        Result result;
        constexpr DWORD known=AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY|
             AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR|AUDCLNT_BUFFERFLAGS_SILENT;
        if((flags&~known)!=0 || !frames || frames!=next) result={ProbeEnd::invalidPacket};
        else if(!qpc || qpc<=rt.lastCaptureQpc ||
                (flags&(AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY|AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR)))
            result=clockFail();
        else {
            auto lane=std::span(rt.cap).first(frames);
            if(flags&AUDCLNT_BUFFERFLAGS_SILENT) std::fill(lane.begin(),lane.end(),0.f);
            else if(!data) result={ProbeEnd::invalidPacket};
            else for(std::size_t i=0;i<lane.size();++i)
                std::memcpy(&lane[i],data+(i*f.channels+channel)*sizeof(float),sizeof(float));
        }
        const auto returned=capture.capture->ReleaseBuffer(frames==next?frames:0);
        if(returned!=S_OK) return native(returned);
        capture.packetOutstanding=false;
        if(!result.ok()) return result;
        if(stop.stop_requested()) return {ProbeEnd::cancelled};
        if(bound.captureIdForNativeBinding().empty() || bound.playbackIdForNativeBinding().empty())
            return {ProbeEnd::staleSelection};
        rt.lastCaptureQpc=qpc;
        const auto mono=std::span(rt.cap).first(frames);
#ifdef VOXGLEAM_WASAPI_LAB_COMPILED
        if(lab) {
            if(!lab->owner.append(epoch,lab->current.observe(),{device,qpc,true,false},mono))
                return {ProbeEnd::fifoFault};
            continue;
        }
#endif
        const auto read=rt.bridge.push(epoch,{device,true,false},{mono,mono});
        if(read!=ac::Code::accepted)
            return read==ac::Code::invalidClock?clockFail():Result{ProbeEnd::fifoFault};
    }
    // Don't spend unbounded time draining never-ending capture packets.
    UINT32 remaining{};
    const auto hr=capture.capture->GetNextPacketSize(&remaining);
    return hr!=S_OK?native(hr):remaining?Result{ProbeEnd::invalidPacket}:Result{};
}

[[nodiscard]] HRESULT submitSilence(WindowsLeg& play,unsigned n) noexcept {
    BYTE* packet{};
    auto hr=play.render->GetBuffer(n,&packet);
    if(hr!=S_OK) return hr;
    play.packetOutstanding=true;
    // Intentionally never copy or expose capture, even after the bridge
    // stabilizes. SILENT isn't a route, and bypasses all host DSP/audio buses.
    hr=play.render->ReleaseBuffer(n,AUDCLNT_BUFFERFLAGS_SILENT);
    if(hr==S_OK) play.packetOutstanding=false;
    return hr==S_OK&&!packet?E_UNEXPECTED:hr;
}

#ifdef VOXGLEAM_WASAPI_LAB_COMPILED
[[nodiscard]] bool stillBound(const MetadataBinding& bound,const std::stop_token& stop) noexcept {
    return !stop.stop_requested() && !bound.captureIdForNativeBinding().empty() &&
           !bound.playbackIdForNativeBinding().empty();
}

[[nodiscard]] bool currentQpc(candidate::Qpc stamp,unsigned period,unsigned rate) noexcept {
    LARGE_INTEGER clock{}, frequency{};
    if(!stamp || !QueryPerformanceCounter(&clock) || !QueryPerformanceFrequency(&frequency) ||
        clock.QuadPart<0 || frequency.QuadPart<=0) return false;
    const double now=static_cast<double>(clock.QuadPart)*10'000'000./frequency.QuadPart;
    const auto age=now-static_cast<double>(stamp);
    // Final send only with a recent OS position witness. A callback count or
    // nominal periodicity is insufficient. Reject future/stale observations.
    return age>=0 && age<=2.*period*10'000'000./rate;
}

[[nodiscard]] Result fillLab(WindowsLeg& cap,WindowsLeg& play,Runtime& rt,
    const Inspection& inspected,const MetadataBinding& bound,const ProbeRequest& req,
    const std::stop_token& stop,LabContext& lab) {
    UINT32 padding{};
    auto hr=play.client->GetCurrentPadding(&padding);
    if(hr!=S_OK || padding>play.size) return native(hr==S_OK?E_UNEXPECTED:hr);
    if(play.size-padding<req.period) return {};
    // Private lease and stop share this transaction. Refresh exact devices,
    // access and mix format before the packet, rather than holding the packet
    // across metadata calls. Previously submitted audio cannot be retracted.
    const std::lock_guard gate(lab.submit);
    if(!stillBound(bound,stop))
        return {stop.stop_requested()?ProbeEnd::cancelled:ProbeEnd::staleSelection};
    const auto current=labwin::readCurrent({*cap.endpoint,*cap.client},
        {*play.endpoint,*play.client},inspected,lab.review);
    const auto time=labwin::readPlayClock(*play.client,*play.clock,inspected.pair->playback,rt.submitted);
    if(!time.trustedPositionAndPadding || !currentQpc(time.qpc,req.period,req.rate)) return clockFail();
    const auto ticket=lab.owner.stage(epoch,current.observe(),time);
    if(!ticket.epoch) return {ProbeEnd::fifoFault};
    if(!stillBound(bound,stop))
        return {stop.stop_requested()?ProbeEnd::cancelled:ProbeEnd::staleSelection};
    if(!currentQpc(time.qpc,req.period,req.rate)) return clockFail();

    BYTE* packet{};
    hr=play.render->GetBuffer(req.period,&packet);
    if(hr!=S_OK) return native(hr);
    play.packetOutstanding=true;
    bool ready=false;
    candidate::Verdict decision=candidate::Verdict::stopped;
    if(packet && stillBound(bound,stop) && currentQpc(time.qpc,req.period,req.rate)) {
        decision=candidate::NativeLabTransfer::copy(lab.owner,ticket,current.observe(),packet,req.period);
        ready=decision==candidate::Verdict::shadowCandidate &&
              stillBound(bound,stop) && currentQpc(time.qpc,req.period,req.rate);
    }
    backing::Stamp bed{};
    const backing::Witness bedWitness{epoch,ticket.block,current.capture.exact,current.playback.exact,
                                      req.rate,req.period};
    if(ready && lab.backingBound) {
        const auto bytes=static_cast<std::size_t>(req.period)*2*sizeof(float);
        bed=lab.backingLane->mix(bedWitness,{reinterpret_cast<std::byte*>(packet),bytes});
        // A late stop/revocation after mixing silences the entire current
        // packet; no background samples can escape in the mic-only output.
        const bool commit=lab.backingLane->finalCheck(bedWitness,bed);
        ready=commit && stillBound(bound,stop) && currentQpc(time.qpc,req.period,req.rate) &&
              lab.backingLane->readyToRelease(bedWitness,bed);
    }
    if(!ready && packet) SecureZeroMemory(packet,static_cast<std::size_t>(req.period)*2*sizeof(float));
    // The only non-silent branch in the lab: exact packet, one ticket,
    // bounded candidate and fresh proof. No fallback. Off by default.
    hr=play.render->ReleaseBuffer(req.period,ready?0:AUDCLNT_BUFFERFLAGS_SILENT);
    if(hr==S_OK) play.packetOutstanding=false;
    if(lab.backingBound && (bed.block || hr!=S_OK))
        lab.backingLane->finished(bedWitness,bed,hr==S_OK,ready);
    lab.owner.nativeReleaseAck(ticket,hr==S_OK);
    if(hr!=S_OK) return native(hr);
    rt.submitted+=req.period;
    if(ready) lab.framesCommittedWithoutSilence+=req.period;
    if(stop.stop_requested()) return {ProbeEnd::cancelled};
    if(!packet) return {ProbeEnd::invalidPacket};
    if(decision==candidate::Verdict::priming ||
       (decision==candidate::Verdict::shadowCandidate && ready)) return {};
    return decision==candidate::Verdict::stopped?clockFail():Result{ProbeEnd::fifoFault};
}

[[nodiscard]] Result driveLab(WindowsLeg& cap,WindowsLeg& play,Runtime& rt,
    const Inspection& inspected,const MetadataBinding& bound,const ProbeRequest& req,
    std::stop_token stop,LabContext& lab) {
    const auto readPair=[&] {
        return labwin::readCurrent({*cap.endpoint,*cap.client},{*play.endpoint,*play.client},inspected,lab.review);
    };
    if(!stillBound(bound,stop))
        return {stop.stop_requested()?ProbeEnd::cancelled:ProbeEnd::staleSelection};
    if(play.size<req.period || play.size>512) return {ProbeEnd::invalidRequest};
    lab.current=readPair();
    const candidate::Policy policy{lab.review.approval,{req.rate,req.rate,cap.size,req.period,768,1536,250}};
    if(!lab.owner.attachQuiescent(epoch,bound,policy,inspected,lab.current.observe(),stop))
        return {ProbeEnd::inspectionRejected};
    if(lab.backingLane) {
        if(!lab.backingLane->bind(epoch,bound,req.rate,req.period)) return {ProbeEnd::invalidRequest};
        lab.backingBound=true;
    }
    {
        const std::lock_guard gate(lab.submit);
        if(!stillBound(bound,stop))
            return {stop.stop_requested()?ProbeEnd::cancelled:ProbeEnd::staleSelection};
        auto hr=submitSilence(play,play.size);
        if(hr!=S_OK) return native(hr);
        rt.submitted=play.size;
        if(!stillBound(bound,stop))
            return {stop.stop_requested()?ProbeEnd::cancelled:ProbeEnd::staleSelection};
        hr=play.client->Start();
        if(hr!=S_OK) return native(hr);
        if(!stillBound(bound,stop))
            return {stop.stop_requested()?ProbeEnd::cancelled:ProbeEnd::staleSelection};
        hr=cap.client->Start();
        if(hr!=S_OK) return native(hr);
    }
    const auto began=GetTickCount64();
    auto lastReleaseTick=began;
    const HANDLE events[]{play.event.get(),cap.event.get()};
    while(stillBound(bound,stop)) {
        const auto now=GetTickCount64();
        if(now-began>=req.durationMs)
            return {lab.framesCommittedWithoutSilence?ProbeEnd::elapsed:ProbeEnd::noBridgedBlocks};
        if(now-lastReleaseTick>100) return clockFail();
        const auto next=WaitForMultipleObjects(2,events,FALSE,10);
        if(next==WAIT_TIMEOUT) continue;
        if(next==WAIT_FAILED) return native(lastError());
        if(next!=WAIT_OBJECT_0 && next!=WAIT_OBJECT_0+1) return native(E_UNEXPECTED);
        if(!stillBound(bound,stop)) break;
        // Debug owner only: snapshots can allocate. No COM discovery or GUI
        // callbacks inside the GetBuffer-to-ReleaseBuffer transaction.
        lab.current=readPair();
        const auto capHealth=lab.current.capture.health,playHealth=lab.current.playback.health;
        if(capHealth!=candidate::NativeHealth::present || playHealth!=candidate::NativeHealth::present)
            return {ProbeEnd::inspectionRejected};
        if(auto c=collect(cap,inspected.pair->capture,req.captureChannel,rt,bound,stop,&lab);!c.ok()) return c;
        if(next==WAIT_OBJECT_0) {
            const auto before=rt.submitted;
            if(auto f=fillLab(cap,play,rt,inspected,bound,req,stop,lab);!f.ok()) return f;
            if(rt.submitted!=before) lastReleaseTick=GetTickCount64();
        }
    }
    return {stop.stop_requested()?ProbeEnd::cancelled:ProbeEnd::staleSelection};
}
#endif

[[nodiscard]] Result fill(WindowsLeg& play,const ProbeRequest& req,Runtime& rt,
    const MetadataBinding& bound,const std::stop_token& stop) noexcept {
    UINT64 position{},qpc{},frequency{};
    auto hr=play.clock->GetFrequency(&frequency);
    if(hr!=S_OK || !frequency || frequency!=rt.freq) return clockFail(hr);
    hr=play.clock->GetPosition(&position,&qpc);
    if(hr!=S_OK || !qpc || (rt.lastPlayQpc && qpc<rt.lastPlayQpc) ||
        position<rt.lastPlayPosition || (position!=rt.lastPlayPosition && qpc==rt.lastPlayQpc))
        return clockFail(hr);
    const auto now=GetTickCount64();
    if(position>rt.lastPlayPosition) {
        if(rt.lastPlayQpc) {
            const double change=static_cast<double>(position-rt.lastPlayPosition)/rt.freq;
            const double elapsed=static_cast<double>(qpc-rt.lastPlayQpc)/10'000'000.;
            // Coarse sanity only. No claim that a hardware offset corresponds
            // to the exact first sample of an upcoming render packet.
            if(change>elapsed+0.020+static_cast<double>(play.size)/req.rate) return clockFail();
        }
        rt.lastAdvancingTick=now;
        rt.playAdvancing=true;
    }
    rt.lastPlayQpc=qpc;
    rt.lastPlayPosition=position;
    if(now-rt.lastAdvancingTick>100) return clockFail();

    UINT32 padding{};
    hr=play.client->GetCurrentPadding(&padding);
    if(hr!=S_OK || padding>play.size) return native(hr==S_OK?E_UNEXPECTED:hr);
    if(play.size-padding<req.period) return {};
    const auto routeOk=[&] {
        return !bound.captureIdForNativeBinding().empty() && !bound.playbackIdForNativeBinding().empty();
    };
    if(stop.stop_requested()) return {ProbeEnd::cancelled};
    if(!routeOk()) return {ProbeEnd::staleSelection};
    // The bridge output index is the next client submission boundary, not a
    // raw device position expressed in unknown units. Require observed cursor
    // progress separately. Full verification of submitted-vs-heard timeline,
    // jitter, and stalls is a later gate before any non-silent ReleaseBuffer.
    if(rt.playAdvancing) {
        auto l=std::span(rt.discardL).first(req.period);
        auto r=std::span(rt.discardR).first(req.period);
        const auto block=rt.bridge.pull(epoch,{rt.submitted,true,false},{l,r});
        SecureZeroMemory(l.data(),l.size_bytes());
        SecureZeroMemory(r.data(),r.size_bytes());
        if(!block.outputKnown || (block.code!=ac::Code::ready && block.code!=ac::Code::priming))
            return block.code==ac::Code::invalidClock?clockFail():Result{ProbeEnd::fifoFault};
    }
    if(stop.stop_requested()) return {ProbeEnd::cancelled};
    if(!routeOk()) return {ProbeEnd::staleSelection};
    hr=submitSilence(play,req.period);
    if(hr!=S_OK) return native(hr);
    rt.submitted+=req.period;
    return {};
}

[[nodiscard]] Result drive(WindowsLeg& cap,WindowsLeg& play,Runtime& rt,const InspectedPair& pair,
    const MetadataBinding& bound,const ProbeRequest& req,std::stop_token stop) noexcept {
    const auto leaseValid=[&] {
        return !bound.captureIdForNativeBinding().empty() && !bound.playbackIdForNativeBinding().empty();
    };
    if(stop.stop_requested()) return {ProbeEnd::cancelled};
    if(!leaseValid()) return {ProbeEnd::staleSelection};
    if(!rt.bridge.configureQuiescent(epoch,{req.rate,req.rate,cap.size,req.period,768,1536,250}))
        return {ProbeEnd::invalidRequest};
    auto hr=play.clock->GetFrequency(&rt.freq);
    if(hr!=S_OK || !rt.freq) return clockFail(hr);
    hr=submitSilence(play,play.size);
    if(hr!=S_OK) return native(hr);
    rt.submitted=play.size;
    if(stop.stop_requested()) return {ProbeEnd::cancelled};
    if(!leaseValid()) return {ProbeEnd::staleSelection};
    hr=play.client->Start();
    if(hr!=S_OK) return native(hr);
    if(stop.stop_requested()) return {ProbeEnd::cancelled};
    if(!leaseValid()) return {ProbeEnd::staleSelection};
    hr=cap.client->Start();
    if(hr!=S_OK) return native(hr);
    const auto began=GetTickCount64();
    rt.lastAdvancingTick=began;
    auto lastPairCheck=began;
    const HANDLE events[]{play.event.get(),cap.event.get()};
    while(!stop.stop_requested()) {
        if(bound.captureIdForNativeBinding().empty() || bound.playbackIdForNativeBinding().empty())
            return {ProbeEnd::staleSelection};
        const auto now=GetTickCount64();
        if(now-began>=req.durationMs)
            return {rt.bridge.metrics().renderedFrames?ProbeEnd::elapsed:ProbeEnd::noBridgedBlocks};
        if(now-rt.lastAdvancingTick>100) return clockFail();
        if(now-lastPairCheck>=100) {
            for(auto device:{cap.endpoint.get(),play.endpoint.get()}) {
                DWORD state{};
                hr=device->GetState(&state);
                if(hr!=S_OK || state!=DEVICE_STATE_ACTIVE)
                    return native(hr==S_OK?AUDCLNT_E_DEVICE_INVALIDATED:hr);
            }
            lastPairCheck=now;
        }
        const auto next=WaitForMultipleObjects(2,events,FALSE,10);
        if(next==WAIT_TIMEOUT) continue;
        if(next==WAIT_FAILED) return native(lastError());
        if(next!=WAIT_OBJECT_0 && next!=WAIT_OBJECT_0+1) return native(E_UNEXPECTED);
        // Drain capture first when both events are ready, still bounded work.
        if(stop.stop_requested()) return {ProbeEnd::cancelled};
        if(bound.captureIdForNativeBinding().empty() || bound.playbackIdForNativeBinding().empty())
            return {ProbeEnd::staleSelection};
        if(auto c=collect(cap,pair.capture,req.captureChannel,rt,bound,stop);!c.ok()) return c;
        if(next==WAIT_OBJECT_0) {
            if(auto p=fill(play,req,rt,bound,stop);!p.ok()) return p;
        }
    }
    return {ProbeEnd::cancelled};
}
[[nodiscard]] ProbeReport runProbe(const PairChoice& selected,const CatalogSession& scope,
    ProbeRequest request,std::stop_token stop,LabContext* lab) noexcept {
    ProbeReport report;
    if(request.consent!=ProbeConsent::visibleCaptureAndSilentRender) return report;
    if(!stop.stop_possible() || request.durationMs<100 || request.durationMs>(lab?10000u:5000u)) {
        report.end=ProbeEnd::invalidRequest; return report;
    }
    if(stop.stop_requested()) {report.end=ProbeEnd::cancelled;return report;}
    auto expect=Entry::idle;
    if(!entry.compare_exchange_strong(expect,Entry::held,std::memory_order_acq_rel)) {
        report.end=expect==Entry::sealed?ProbeEnd::closeUnconfirmed:ProbeEnd::anotherProbe;
        return report;
    }
    RunGuard guard;
    const auto lease=scope.lease();
    const InspectRequest check{InspectConsent::inspectSelectedPair,request.rate,request.period,
                               request.captureChannel};
    const auto observed=inspectSharedPair(selected,check,lease,stop);
    report.inspection=observed.status;
    report.failureCode=observed.nativeCode;
    if(observed.status!=InspectStatus::clockUnverified || !observed.pair) {
        report.end=stop.stop_requested()?ProbeEnd::cancelled:ProbeEnd::inspectionRejected;
        return report;
    }
    const Apartment apartment;
    if(FAILED(apartment.result)) {
        report.end=ProbeEnd::nativeFault;
        report.failureCode=static_cast<std::uint32_t>(apartment.result);
        return report;
    }
    WindowsLeg capture,play;
    Runtime rt;
    const auto perform=[&]() -> Result {
        const auto bound=revalidateSelection(selected,lease,stop);
        if(stop.stop_requested()) return {ProbeEnd::cancelled};
        if(!bound) return {ProbeEnd::staleSelection};
        void* raw{};
        const auto created=CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_INPROC_SERVER,
                                            __uuidof(IMMDeviceEnumerator),&raw);
        const Com<IMMDeviceEnumerator> devices(static_cast<IMMDeviceEnumerator*>(raw));
        if(created!=S_OK || !devices) return native(created==S_OK?E_UNEXPECTED:created);
        auto r=init(capture,*devices,*bound,Flow::capture,observed.pair->capture,stop);
        if(r==S_OK) r=init(play,*devices,*bound,Flow::playback,observed.pair->playback,stop);
        if(stop.stop_requested()) return {ProbeEnd::cancelled};
        if(r!=S_OK) return r==E_ABORT?Result{ProbeEnd::staleSelection,r}:native(r);
        const auto fresh=revalidateSelection(selected,lease,stop);
        if(stop.stop_requested()) return {ProbeEnd::cancelled};
        const auto in=bound->captureIdForNativeBinding(),out=bound->playbackIdForNativeBinding();
        if(!fresh || in.empty() || out.empty() || fresh->captureIdForNativeBinding()!=in ||
            fresh->playbackIdForNativeBinding()!=out) return {ProbeEnd::staleSelection};
#ifdef VOXGLEAM_WASAPI_LAB_COMPILED
        if(lab) return driveLab(capture,play,rt,observed,*fresh,request,stop,*lab);
#endif
        return drive(capture,play,rt,*observed.pair,*fresh,request,stop);
    };
    Result result;
    try { result=perform(); }
    catch(const std::bad_alloc&) { result=native(E_OUTOFMEMORY); }
    catch(...) { result=native(E_FAIL); }
    report.end=result.end;
    report.failureCode=static_cast<std::uint32_t>(result.hr);
    report.bridge=rt.bridge.metrics();
    report.silentFramesSubmitted=rt.submitted;
#ifdef VOXGLEAM_WASAPI_LAB_COMPILED
    if(lab) {
        lab->witness=lab->owner.report();
        report.bridge=lab->witness.fifo;
        report.silentFramesSubmitted-=lab->framesCommittedWithoutSilence;
        if(lab->backingBound) lab->backingLane->revoke(epoch);
        lab->owner.nativeFault(epoch,candidate::Verdict::stopped);
    }
#endif
    (void)rt.bridge.reportStop(epoch);
    const bool acquired=capture.initialized||play.initialized;
    // Stop playback first; both legs are closed even when the first fails.
    const auto a=play.close(),b=capture.close();
    if(a!=S_OK || b!=S_OK) {
        report.close=ProbeClose::unconfirmed;
        report.closeCode=static_cast<std::uint32_t>(a!=S_OK?a:b);
        guard.safe=false;
    } else if(acquired) {
        report.close=ProbeClose::closedAndDrained;
        (void)rt.bridge.closeQuiescent(epoch,ac::CloseAck::closedAndDrained);
    }
#ifdef VOXGLEAM_WASAPI_LAB_COMPILED
    if(lab) {
        (void)lab->owner.closedAndDrained(epoch,
            report.close==ProbeClose::closedAndDrained?candidate::CloseReceipt::closedAndDrained:
            report.close==ProbeClose::unconfirmed?candidate::CloseReceipt::failed:candidate::CloseReceipt::unknown);
        if(lab->backingBound) {
            const auto receipt=report.close==ProbeClose::closedAndDrained?CloseReceipt::closedAndDrained:
                               report.close==ProbeClose::unconfirmed?CloseReceipt::failed:CloseReceipt::unknown;
            if(!lab->backingLane->closed(epoch,receipt)) {
                quarantinedBacking=lab->backingLane;
                guard.safe=false;
                report.close=ProbeClose::unconfirmed;
                if(!report.closeCode) report.closeCode=static_cast<std::uint32_t>(E_UNEXPECTED);
            }
        }
    }
#endif
    return report;
}
} // namespace

ProbeReport runAuthorizedSilentProbe(const PairChoice& selected,const CatalogSession& scope,
    ProbeRequest request,std::stop_token stop) noexcept {
    return runProbe(selected,scope,request,stop,nullptr);
}

#ifdef VOXGLEAM_WASAPI_LAB_COMPILED
CatalogRead MonitorLab::candidates() noexcept {
    if(used_.load(std::memory_order_acquire) || stop_.stop_requested())
        return {{InventoryStatus::cancelled},{}};
    return readEndpointCatalog(scope_.lease(),stop_.get_token());
}

void MonitorLab::requestStop() noexcept {
    stop_.request_stop(); // signal even if one SDK ReleaseBuffer hasn't returned
    const std::lock_guard gate(submit_);
    scope_.revoke();
}

LabReport MonitorLab::run(const PairChoice& selected,LabRequest req) noexcept {
    return run(selected,req,{});
}

LabReport MonitorLab::run(const PairChoice& selected,LabRequest req,std::shared_ptr<backing::Lane> source) noexcept {
    if(req.consent!=LabConsent::currentHeadphonesCaptureAndSoftwareMonitor ||
       !req.windowsCaptureAllowed || !req.hardwareDirectMonitoringOff) return {};
    if(req.durationMs<2500 || req.durationMs>10000 || used_.exchange(true,std::memory_order_acq_rel)) {
        LabReport refused; refused.native.end=ProbeEnd::invalidRequest; return refused;
    }
    LabContext lab({candidate::Approval::visibleHeadphonesSoftwareMonitorOnly,true,true},submit_,std::move(source));
    const auto report=runProbe(selected,scope_,
        {ProbeConsent::visibleCaptureAndSilentRender,req.rate,req.period,req.captureChannel,req.durationMs},
        stop_.get_token(),&lab);
    return {report,lab.witness,lab.framesCommittedWithoutSilence};
}
#endif
} // namespace voxgleam::rack::wasapi
#endif
