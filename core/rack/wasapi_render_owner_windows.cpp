#include "wasapi_render_owner_windows.hpp"

#if defined(_WIN32) && defined(VOXGLEAM_ENABLE_WASAPI_RENDER_SHADOW)
namespace voxgleam::rack::wasapi::candidate::windows {
namespace {
struct Free { void operator()(void* p) const noexcept { CoTaskMemFree(p); } };
template<class T> using Alloc=std::unique_ptr<T,Free>;
struct Release { void operator()(IUnknown* p) const noexcept { if(p) p->Release(); } };
NativeHealth health(HRESULT hr) noexcept {
    switch(inspect_detail::failureOf(hr)) {
    case InspectStatus::denied: return NativeHealth::denied;
    case InspectStatus::busy: return NativeHealth::busy;
    case InspectStatus::disconnected: return NativeHealth::disconnected;
    case InspectStatus::unsupportedFormat: return NativeHealth::formatMismatch;
    default: return NativeHealth::driverFault;
    }
}
[[nodiscard]] LegRead readLeg(LegClient leg,Flow want,const EngineSnapshot& previous) {
    LegRead out;
    out.snapshot=previous;
    const auto error=[&](HRESULT hr) {
        out.health=health(hr); return std::move(out);
    };
    LPWSTR raw{};
    auto hr=leg.device.GetId(&raw);
    Alloc<wchar_t> exact(raw);
    if(hr!=S_OK || !exact) return error(hr==S_OK?E_UNEXPECTED:hr);
    std::size_t len=0;
    while(len<=EndpointCatalog::maxIdentityLength && raw[len]) ++len;
    if(!len || len>EndpointCatalog::maxIdentityLength) return error(E_UNEXPECTED);
    out.exact.assign(raw,len);
    DWORD active{};
    hr=leg.device.GetState(&active);
    if(hr!=S_OK || active!=DEVICE_STATE_ACTIVE)
        return error(hr==S_OK?AUDCLNT_E_DEVICE_INVALIDATED:hr);
    void* p{};
    hr=leg.device.QueryInterface(__uuidof(IMMEndpoint),&p);
    std::unique_ptr<IMMEndpoint,Release> endpoint(static_cast<IMMEndpoint*>(p));
    if(hr!=S_OK || !endpoint) return error(hr==S_OK?E_UNEXPECTED:hr);
    EDataFlow flow{};
    hr=endpoint->GetDataFlow(&flow);
    if(hr!=S_OK || (flow!=eCapture && flow!=eRender)) return error(hr==S_OK?E_UNEXPECTED:hr);
    out.flow=flow==eCapture?Flow::capture:Flow::playback;
    if(out.flow!=want) return error(E_UNEXPECTED);
    WAVEFORMATEX* current{};
    UINT32 period{};
    hr=leg.client.GetCurrentSharedModeEnginePeriod(&current,&period);
    Alloc<WAVEFORMATEX> currentOwner(current);
    if(hr!=S_OK || !currentOwner) return error(hr==S_OK?E_UNEXPECTED:hr);
    const auto fmt=inspect_detail::normalize(*current);
    if(!fmt) return error(AUDCLNT_E_UNSUPPORTED_FORMAT);
    out.snapshot.rate=fmt->rate; out.snapshot.channels=fmt->channels;
    out.snapshot.channelMask=fmt->mask; out.snapshot.frames=period;
    hr=leg.client.GetSharedModeEnginePeriod(current,&out.snapshot.defaultFrames,
        &out.snapshot.fundamental,&out.snapshot.minimum,&out.snapshot.maximum);
    if(hr!=S_OK) return error(hr);
    out.health=NativeHealth::present;
    return out;
}
} // namespace

PairRead readCurrent(LegClient capture,LegClient render,const Inspection& prior,
                     Authorizations review) noexcept {
    if(prior.status!=InspectStatus::clockUnverified || !prior.pair) return {};
    try {
        return {readLeg(capture,Flow::capture,prior.pair->capture),
                readLeg(render,Flow::playback,prior.pair->playback),review};
    } catch(...) { return {}; }
}

PlayTime readPlayClock(IAudioClient3& stream,IAudioClock& clock,const EngineSnapshot& format,
                       std::uint64_t committed) noexcept {
    if((format.rate!=44100 && format.rate!=48000) ||
       (format.frames!=128 && format.frames!=256)) return {};
    UINT32 capacity{}, before{}, after{};
    UINT64 position{}, qpc{}, frequency{};
    if(stream.GetBufferSize(&capacity)!=S_OK || capacity<format.frames || capacity>512 ||
       stream.GetCurrentPadding(&before)!=S_OK || before>capacity-format.frames || before>committed ||
       clock.GetFrequency(&frequency)!=S_OK || !frequency ||
       clock.GetPosition(&position,&qpc)!=S_OK || !qpc ||
       stream.GetCurrentPadding(&after)!=S_OK || before!=after)
        return {};
    // Coarse plausibility, not hardware synchronization: packet boundaries
    // can differ from the time of the IAudioClock observation. The owner also
    // requires each block to agree with the committed sequence and checks the
    // change over two seconds. Never infer cadence from successful waits.
    const auto positionFrames=static_cast<double>(position)/static_cast<double>(frequency)*format.rate;
    const auto consumedFrames=static_cast<double>(committed-after);
    if(std::abs(positionFrames-consumedFrames)>format.frames) return {};
    return {position,frequency,qpc,committed,after,capacity,true,false};
}

bool attachShadowOwner(Owner& owner,Epoch epoch,const PairChoice& selected,const CatalogSession& scope,
    const Inspection& prior,LegClient capture,LegClient render,Authorizations review,
    Policy policy,std::stop_token stop) noexcept {
    // This binds a shadow state to existing native clients. It is never
    // authorization for the caller to acquire native resources in advance.
    if(!stop.stop_possible() || stop.stop_requested() ||
       review.approval!=Approval::visibleHeadphonesSoftwareMonitorOnly ||
       !review.capturePrivacyGranted || !review.hardwareDirectMonitoringOff ||
       prior.status!=InspectStatus::clockUnverified || !prior.pair) return false;
    auto binding=revalidateSelection(selected,scope.lease(),stop);
    if(!binding || stop.stop_requested()) return false;
    const auto fresh=readCurrent(capture,render,prior,review);
    return owner.attachQuiescent(epoch,std::move(*binding),policy,prior,fresh.observe(),stop);
}

HRESULT releaseReservedSilence(IAudioRenderClient& renderService,UINT32 frames,Owner& owner,
    Ticket t,LegClient capture,LegClient render,const Inspection& inspected,Authorizations review) noexcept {
    // For diagnostics only; fresh COM metadata reads can allocate and aren't
    // an acceptable future realtime transmit implementation. All gates are
    // still evaluated, even though no observable audio can escape.
    if(t.epoch && inspected.pair && frames==inspected.pair->playback.frames) {
        const auto fresh=readCurrent(capture,render,inspected,review);
        (void)owner.finalCheck(t,fresh.observe());
    } else if(t.epoch) owner.nativeFault(t.epoch,Verdict::driverFault);
    // Always balance the preceding *successful* GetBuffer on the originating
    // worker with the exact reserved frame count. No data ever copied.
    const auto hr=renderService.ReleaseBuffer(frames,AUDCLNT_BUFFERFLAGS_SILENT);
    owner.nativeReleaseAck(t,hr==S_OK);
    return hr;
}
} // namespace voxgleam::rack::wasapi::candidate::windows
#endif
