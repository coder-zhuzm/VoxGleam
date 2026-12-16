#include "wasapi_format_windows.hpp"

namespace voxgleam::rack::wasapi {
namespace {
using namespace inspect_detail;
struct Release {
    template<class T> void operator()(T* value) const noexcept { if (value) value->Release(); }
};
struct Free {
    template<class T> void operator()(T* value) const noexcept { CoTaskMemFree(value); }
};
template<class T> using Com=std::unique_ptr<T,Release>;
template<class T> using Alloc=std::unique_ptr<T,Free>;
struct Mta {
    const HRESULT result{CoInitializeEx(nullptr,COINIT_MULTITHREADED)};
    ~Mta() { if (SUCCEEDED(result)) CoUninitialize(); }
};
SnapshotRead failed(HRESULT hr) noexcept {
    return {{},failureOf(hr),static_cast<std::uint32_t>(hr)};
}
SnapshotRead changed() noexcept { return {{},Status::staleSelection}; }
bool exactId(const wchar_t* got,std::wstring_view want) noexcept {
    if (!got || want.empty()) return false;
    for (const auto c:want) if (*got++!=c) return false;
    return *got==0;
}

// No GetDefaultAudioEndpoint, Initialize, Start, GetService, capture packets,
// property writes or device settings. Activate only a short-lived metadata
// client, query its current shared format/period, release on this worker.
struct NativeReader {
    CatalogSession::Lease lease;
    BindingRead resolve(const PairChoice& selected,std::stop_token stop) const {
        auto snapshot=readEndpointCatalog(lease,stop);
        const auto& info=snapshot.inventory;
        if (info.status==InventoryStatus::cancelled) return {{},Status::cancelled};
        if (info.status!=InventoryStatus::ok)
            return {{},failureOf(static_cast<HRESULT>(info.errorCode)),info.errorCode};
        return {snapshot.catalog.validateMetadataOnly(selected)};
    }
    SnapshotRead read(const MetadataBinding& binding,Flow flow,std::stop_token stop) const {
        const auto effectiveId=[&] {
            return flow==Flow::capture?binding.captureIdForNativeBinding():binding.playbackIdForNativeBinding();
        };
        const auto exact=effectiveId();
        if (stop.stop_requested()) return {{},Status::cancelled};
        if (exact.empty() || exact.size()>EndpointCatalog::maxIdentityLength ||
            exact.find(L'\0')!=std::wstring_view::npos) return changed();
        const std::wstring id(exact);
        void* raw{};
        auto hr=CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_INPROC_SERVER,
                                  __uuidof(IMMDeviceEnumerator),&raw);
        Com<IMMDeviceEnumerator> enumerator(static_cast<IMMDeviceEnumerator*>(raw));
        if (hr!=S_OK || !enumerator) return failed(hr);
        IMMDevice* endpointRaw{};
        hr=enumerator->GetDevice(id.c_str(),&endpointRaw);
        Com<IMMDevice> endpoint(endpointRaw);
        if (hr!=S_OK || !endpoint) return failed(hr);
        LPWSTR idRaw{};
        hr=endpoint->GetId(&idRaw);
        Alloc<wchar_t> observed(idRaw);
        if (hr!=S_OK) return failed(hr);
        if (!exactId(observed.get(),exact)) return changed();
        DWORD state{};
        hr=endpoint->GetState(&state);
        if (hr!=S_OK) return failed(hr);
        if (state!=DEVICE_STATE_ACTIVE) return {{},Status::disconnected};
        raw=nullptr;
        hr=endpoint->QueryInterface(__uuidof(IMMEndpoint),&raw);
        Com<IMMEndpoint> role(static_cast<IMMEndpoint*>(raw));
        if (hr!=S_OK || !role) return failed(hr);
        EDataFlow actual{};
        hr=role->GetDataFlow(&actual);
        if (hr!=S_OK) return failed(hr);
        if (actual!=(flow==Flow::capture?eCapture:eRender)) return changed();
        if (stop.stop_requested()) return {{},Status::cancelled};
        raw=nullptr;
        if (effectiveId()!=exact) return changed();
        hr=endpoint->Activate(__uuidof(IAudioClient),CLSCTX_ALL,nullptr,&raw);
        Com<IAudioClient> client(static_cast<IAudioClient*>(raw));
        if (hr!=S_OK || !client) return failed(hr);
        raw=nullptr;
        // On Windows 10 or older builds without Client3 report unsupported.
        // No guessing the period, default device or shared stream fallback.
        hr=client->QueryInterface(__uuidof(IAudioClient3),&raw);
        Com<IAudioClient3> client3(static_cast<IAudioClient3*>(raw));
        if (hr==E_NOINTERFACE || hr==E_NOTIMPL)
            return {{},Status::client3Unavailable,static_cast<std::uint32_t>(hr)};
        if (hr!=S_OK || !client3) return failed(hr);

        if (stop.stop_requested()) return {{},Status::cancelled};
        WAVEFORMATEX* mixRaw{};
        hr=client->GetMixFormat(&mixRaw);
        Alloc<WAVEFORMATEX> mix(mixRaw);
        if (hr!=S_OK || !mix) return failed(hr);
        const auto format=normalize(*mix);
        if (!format) return {{},Status::unsupportedFormat};
        WAVEFORMATEX* closestRaw{};
        hr=client->IsFormatSupported(AUDCLNT_SHAREMODE_SHARED,mix.get(),&closestRaw);
        Alloc<WAVEFORMATEX> closest(closestRaw);
        if (hr==S_FALSE || (hr==S_OK && closest))
            return {{},Status::unsupportedFormat,static_cast<std::uint32_t>(hr)};
        if (hr!=S_OK) return failed(hr);
        if (stop.stop_requested()) return {{},Status::cancelled};
        UINT32 def{},fundamental{},minimum{},maximum{};
        hr=client3->GetSharedModeEnginePeriod(mix.get(),&def,&fundamental,&minimum,&maximum);
        if (hr!=S_OK) return failed(hr);
        UINT32 period{};
        WAVEFORMATEX* currentRaw{};
        hr=client3->GetCurrentSharedModeEnginePeriod(&currentRaw,&period);
        Alloc<WAVEFORMATEX> current(currentRaw);
        if (hr!=S_OK || !current) return failed(hr);
        const auto currentFormat=normalize(*current);
        if (!currentFormat) return {{},Status::unsupportedFormat};
        if (*format!=*currentFormat) return {{},Status::observationChanged};
        hr=endpoint->GetState(&state);
        if (hr!=S_OK) return failed(hr);
        if (state!=DEVICE_STATE_ACTIVE) return {{},Status::disconnected};
        return {EngineSnapshot{format->rate,format->channels,format->mask,
                               period,def,fundamental,minimum,maximum}};
    }
};
} // namespace

Inspection inspectSharedPair(const PairChoice& selected,InspectRequest req,
                             CatalogSession::Lease lease,std::stop_token stop) noexcept {
    if (stop.stop_requested()) return {InspectStatus::cancelled};
    if (req.consent!=InspectConsent::inspectSelectedPair) return {};
    if (!inspect_detail::validRequest(req)) return {InspectStatus::invalidRequest};
    const Mta mta;
    if (FAILED(mta.result))
        return {InspectStatus::serviceFailure,{},static_cast<std::uint32_t>(mta.result)};
    NativeReader reader{std::move(lease)};
    return inspect_detail::inspect(reader,selected,req,stop);
}
} // namespace voxgleam::rack::wasapi
