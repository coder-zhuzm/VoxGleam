#include "core/recording/wasapi_mic_activation.hpp"

#if defined(_WIN32) && defined(VOXGLEAM_ENABLE_WINDOWS_EXPLICIT_MIC_ACTIVATION) && VOXGLEAM_ENABLE_WINDOWS_EXPLICIT_MIC_ACTIVATION
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <objidl.h>

namespace voxgleam::recording::mic_activation {
namespace {
struct Release { void operator()(IUnknown* x) const noexcept {if (x) x->Release();} };
template<class T> using Com=std::unique_ptr<T,Release>;
Completion errorStatus(HRESULT hr) noexcept {
    if (hr==E_ACCESSDENIED) return Completion::denied;
    if (hr==HRESULT_FROM_WIN32(ERROR_CANCELLED) || hr==E_ABORT) return Completion::systemCancelled;
    return Completion::failure;
}

class Completed final : public IActivateAudioInterfaceCompletionHandler, public IAgileObject {
public:
    Completed(std::shared_ptr<Gate> gate,Revision id,Target selected) noexcept
        :gate_(std::move(gate)),id_(id),keepTarget_(std::move(selected)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid,void** result) noexcept override {
        if (!result) return E_POINTER;
        *result=nullptr;
        if (IsEqualIID(iid,__uuidof(IUnknown)) || IsEqualIID(iid,__uuidof(IActivateAudioInterfaceCompletionHandler)))
            *result=static_cast<IActivateAudioInterfaceCompletionHandler*>(this);
        else if (IsEqualIID(iid,__uuidof(IAgileObject))) *result=static_cast<IAgileObject*>(this);
        else return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() noexcept override {return ++refs_;}
    ULONG STDMETHODCALLTYPE Release() noexcept override {
        const auto n=--refs_;
        if (!n) delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE ActivateCompleted(IActivateAudioInterfaceAsyncOperation* op) noexcept override {
        // COM pointers stay in this apartment and are released before the
        // reply is published. There is no hidden open/Initialize/Start.
        HRESULT status=E_UNEXPECTED;
        {
            HRESULT performed=E_UNEXPECTED;
            IUnknown* raw{};
            const auto hr=op?op->GetActivateResult(&performed,&raw):E_POINTER;
            const Com<IUnknown> activated(raw);
            status=FAILED(hr)?hr:performed;
            if (SUCCEEDED(status)) {
                void* clientRaw{};
                status=activated ? activated->QueryInterface(__uuidof(IAudioClient),&clientRaw):E_UNEXPECTED;
                const Com<IAudioClient> client(static_cast<IAudioClient*>(clientRaw));
                if (SUCCEEDED(status) && !client) status=E_UNEXPECTED;
            }
        }
        try {
            gate_->complete(id_,SUCCEEDED(status)?Completion::interfaceReturned:errorStatus(status),
                            static_cast<std::uint32_t>(status));
        } catch(...) {return E_FAIL;}
        return S_OK;
    }
    [[nodiscard]] std::wstring_view path() const noexcept {return keepTarget_.pathForActivation();}
private:
    std::atomic<ULONG> refs_{1};
    const std::shared_ptr<Gate> gate_;
    const Revision id_;
    const Target keepTarget_;
};
}

bool requestOnForegroundSta(std::shared_ptr<Gate> gate,Revision id) noexcept {
    if (!gate) return false;
    bool claimed=false;
    try {
        auto selected=gate->claim(id);
        if (!selected) return false;
        claimed=true;
        APTTYPE type{};
        APTTYPEQUALIFIER qualifier{};
        const auto apt=CoGetApartmentType(&type,&qualifier);
        DWORD process{};
        const HWND foreground=GetForegroundWindow();
        const auto foregroundThread=foreground?GetWindowThreadProcessId(foreground,&process):0;
        if (FAILED(apt) || (type!=APTTYPE_STA && type!=APTTYPE_MAINSTA) ||
            process!=GetCurrentProcessId() || foregroundThread!=GetCurrentThreadId()) {
            gate->complete(id,Completion::wrongThread,FAILED(apt)?static_cast<std::uint32_t>(apt):0);
            return false;
        }
        auto* callback=new Completed(gate,id,std::move(*selected));
        const Com<IActivateAudioInterfaceCompletionHandler> holder(callback);
        const auto exact=callback->path();
        if (exact.empty()) {gate->complete(id,Completion::revoked); return false;}
        IActivateAudioInterfaceAsyncOperation* raw{};
        const auto hr=ActivateAudioInterfaceAsync(exact.data(),__uuidof(IAudioClient),nullptr,callback,&raw);
        const Com<IActivateAudioInterfaceAsyncOperation> op(raw);
        if (FAILED(hr) || !op) {
            const auto error=FAILED(hr)?hr:E_UNEXPECTED;
            gate->complete(id,errorStatus(error),static_cast<std::uint32_t>(error));
            return false;
        }
        return true;
    } catch(...) {
        if (claimed) {
            try {gate->complete(id,Completion::failure,static_cast<std::uint32_t>(E_FAIL));}
            catch(...) {}
        }
        return false;
    }
}
}
#endif
