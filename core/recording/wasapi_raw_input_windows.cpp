#include "core/recording/wasapi_raw_input.hpp"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmdeviceapi.h>
#include <objbase.h>
#include <propidl.h>

namespace voxgleam::recording::wasapi_raw {
namespace {
struct Apartment {
    HRESULT result=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    ~Apartment(){if (SUCCEEDED(result)) CoUninitialize();}
};
struct ComRelease {void operator()(IUnknown* p) const noexcept {if (p) p->Release();}};
template<class T> using Com=std::unique_ptr<T,ComRelease>;
struct Prop {
    PROPVARIANT value{};
    ~Prop(){PropVariantClear(&value);}
};
// PKEY_AudioEndpoint_StableId (optional Windows SDK property, no new DLL).
constexpr PROPERTYKEY stableKey{{0x1da5d803,0xd492,0x4edd,{0x8c,0x23,0xe0,0xc0,0xff,0xee,0x7f,0x0e}},12};
struct IdRelease {void operator()(wchar_t* p) const noexcept {CoTaskMemFree(p);}};
Result failure(HRESULT hr) noexcept {
    return {hr==E_ACCESSDENIED?NativeCheck::denied:NativeCheck::unavailable,static_cast<std::uint32_t>(hr)};
}
}

Result checkCaptureIdentity(const wa::CaptureChoice& choice,std::stop_token stop) noexcept {
    try {
        if (stop.stop_requested()) return {NativeCheck::cancelled};
        const auto id=choice.captureIdForNativeCheck();
        if (id.empty()) return {};
        const Apartment com;
        if (FAILED(com.result)) return failure(com.result);
        void* rawEnum{};
        auto hr=CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_INPROC_SERVER,
                                 __uuidof(IMMDeviceEnumerator),&rawEnum);
        const Com<IMMDeviceEnumerator> enumerator(static_cast<IMMDeviceEnumerator*>(rawEnum));
        if (FAILED(hr) || !enumerator) return failure(FAILED(hr)?hr:E_UNEXPECTED);

        if (choice.captureIdForNativeCheck().empty()) return {};
        IMMDevice* rawDevice{};
        hr=enumerator->GetDevice(id.data(),&rawDevice); // exact native ID, never default
        const Com<IMMDevice> device(rawDevice);
        if (hr==HRESULT_FROM_WIN32(ERROR_NOT_FOUND)) return {};
        if (FAILED(hr) || !device) return failure(FAILED(hr)?hr:E_UNEXPECTED);

        LPWSTR rawId{};
        hr=device->GetId(&rawId);
        const std::unique_ptr<wchar_t,IdRelease> got(rawId);
        if (FAILED(hr)) return failure(hr);
        if (!got) return {};
        for (std::size_t i=0;i<=id.size();++i) {
            const auto want=i<id.size()?id[i]:L'\0';
            if (got.get()[i]!=want) return {};
        }
        void* rawFlow{};
        hr=device->QueryInterface(__uuidof(IMMEndpoint),&rawFlow);
        const Com<IMMEndpoint> endpoint(static_cast<IMMEndpoint*>(rawFlow));
        if (FAILED(hr) || !endpoint) return failure(FAILED(hr)?hr:E_UNEXPECTED);
        EDataFlow flow{};
        hr=endpoint->GetDataFlow(&flow);
        if (FAILED(hr)) return failure(hr);
        if (flow!=eCapture) return {};
        // Property missing on older systems may be session-only. A previously
        // supplied StableId must still match. A malformed value, denied store
        // or unknown error may not downgrade it to a session-only identity.
        IPropertyStore* rawStore{};
        hr=device->OpenPropertyStore(STGM_READ,&rawStore);
        const Com<IPropertyStore> store(rawStore);
        if (FAILED(hr) || !store) return failure(FAILED(hr)?hr:E_UNEXPECTED);
        Prop stable;
        hr=store->GetValue(stableKey,&stable.value);
        std::wstring_view stableId;
        if (SUCCEEDED(hr) && stable.value.vt==VT_LPWSTR) {
            if (!stable.value.pwszVal) return {};
            std::size_t n=0;
            while(n<=wa::EndpointCatalog::maxIdentityLength && stable.value.pwszVal[n]) ++n;
            if (!n || n>wa::EndpointCatalog::maxIdentityLength) return {};
            stableId={stable.value.pwszVal,n};
        } else if (SUCCEEDED(hr)) {
            if (stable.value.vt!=VT_EMPTY) return {};
        } else if (hr!=HRESULT_FROM_WIN32(ERROR_NOT_FOUND)) return failure(hr);
        if (!choice.matchesNativeVerification(id,stableId)) return {};

        DWORD state{};
        hr=device->GetState(&state);
        if (FAILED(hr)) return failure(hr);
        if (stop.stop_requested()) return {NativeCheck::cancelled};
        if (state!=DEVICE_STATE_ACTIVE || choice.captureIdForNativeCheck().empty()) return {};
        return {NativeCheck::eligibleMetadataOnly}; // not authorization, format, or an open handle
    } catch(...) {
        return failure(E_FAIL);
    }
}
}
