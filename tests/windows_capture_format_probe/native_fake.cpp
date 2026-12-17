// Windows SDK only. STACK fake IAudioClient; no devices, activation calls,
// permission requests or audio. COM is initialized solely to test owner MTA.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h> // SDK may define macros before the portable header
#include "core/recording/windows_capture_format_probe_windows.hpp"
#include <cstdio>

namespace f=voxgleam::recording::windows_capture_format;
namespace act=voxgleam::recording::mic_activation;
struct Fake final : IAudioClient {
    unsigned mixCalls{},otherCalls{};
    bool unsupported{};
    IAudioClient** replaced{};
    IAudioClient* alternative{};
    HRESULT forbidden() noexcept {++otherCalls; return E_UNEXPECTED;}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID,void**) noexcept override {return forbidden();}
    ULONG STDMETHODCALLTYPE AddRef() noexcept override {++otherCalls; return 1;}
    ULONG STDMETHODCALLTYPE Release() noexcept override {++otherCalls; return 1;}
    HRESULT STDMETHODCALLTYPE Initialize(AUDCLNT_SHAREMODE,DWORD,REFERENCE_TIME,REFERENCE_TIME,
                                          const WAVEFORMATEX*,LPCGUID) noexcept override {return forbidden();}
    HRESULT STDMETHODCALLTYPE GetBufferSize(UINT32*) noexcept override {return forbidden();}
    HRESULT STDMETHODCALLTYPE GetStreamLatency(REFERENCE_TIME*) noexcept override {return forbidden();}
    HRESULT STDMETHODCALLTYPE GetCurrentPadding(UINT32*) noexcept override {return forbidden();}
    HRESULT STDMETHODCALLTYPE IsFormatSupported(AUDCLNT_SHAREMODE,const WAVEFORMATEX*,WAVEFORMATEX**) noexcept override {
        return forbidden();
    }
    HRESULT STDMETHODCALLTYPE GetMixFormat(WAVEFORMATEX** result) noexcept override {
        ++mixCalls;
        if(!result) return E_POINTER;
        *result=static_cast<WAVEFORMATEX*>(CoTaskMemAlloc(sizeof(WAVEFORMATEX)));
        if(!*result) return E_OUTOFMEMORY;
        const WORD tag=unsupported?WAVE_FORMAT_PCM:WAVE_FORMAT_IEEE_FLOAT;
        **result=WAVEFORMATEX{tag,2,48000,384000,8,32,0};
        if(replaced) *replaced=alternative;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDevicePeriod(REFERENCE_TIME*,REFERENCE_TIME*) noexcept override {return forbidden();}
    HRESULT STDMETHODCALLTYPE Start() noexcept override {return forbidden();}
    HRESULT STDMETHODCALLTYPE Stop() noexcept override {return forbidden();}
    HRESULT STDMETHODCALLTYPE Reset() noexcept override {return forbidden();}
    HRESULT STDMETHODCALLTYPE SetEventHandle(HANDLE) noexcept override {return forbidden();}
    HRESULT STDMETHODCALLTYPE GetService(REFIID,void**) noexcept override {return forbidden();}
};
struct Retained final : f::RetainedOwner {
    IAudioClient* same{};
    f::Current binding{L"capture-fake",10,20,30,40,50,true,true};
    f::Current inspectBinding() const noexcept override {return binding;}
    IAudioClient* exactUninitializedClient() const noexcept override {return same;}
};
struct Policy final : f::ho::PermissionSource {
    f::ho::Evidence read(const f::ho::Offer& o) noexcept override {
        return {o.nonce,o.input.catalog,o.input.incarnation,18,f::ho::Access::allowed};
    }
};
int main() {
    if(FAILED(CoInitializeEx(nullptr,COINIT_MULTITHREADED))) return 1;
    struct Com {~Com(){CoUninitialize();}} apartment;
    Fake existing,other;
    Retained retained;
    retained.same=&existing;
    auto native=f::makeWindowsFormatReader(retained);
    if(!native || existing.mixCalls || other.mixCalls) return 2;
    Policy policy;
    const act::InterfaceRow row{L"capture-fake",act::Source::exactActiveCaptureInterface};
    act::InterfaceDirectory catalog(std::span(&row,1));
    const auto selected=catalog.choose(1);
    if(!selected) return 3;
    const auto relay=std::make_shared<std::atomic<f::ho::Access>>(f::ho::Access::allowed);
    f::Probe probe(*native,{{10,*selected,{1,30,20,0,0,0}},relay},policy,18,40,true);
    const auto pass=probe.review({1,50,true});
    if(pass.status!=f::Status::ready || !pass.proof || pass.proof->format.channels!=2 ||
       pass.proof->format.rate!=48000 || pass.proof->format.channelMask!=3 || existing.mixCalls!=1) return 4;
    if(!probe.forRecord({2,50,true},1,0) || existing.mixCalls!=2) return 5;
    existing.unsupported=true;
    if(probe.review({3,50,true}).status!=f::Status::formatRejected || existing.mixCalls!=3) return 6;
    existing.unsupported=false;
    existing.replaced=&retained.same; existing.alternative=&other;
    if(probe.review({4,50,true}).status!=f::Status::stale || existing.mixCalls!=4) return 7;
    if(probe.review({5,50,true}).status!=f::Status::stale ||
       existing.otherCalls || other.otherCalls || other.mixCalls) return 8;
    std::puts("PASS existing Windows owner MTA fake: only GetMixFormat, native descriptor checked, swapped pointer rejected.");
}
