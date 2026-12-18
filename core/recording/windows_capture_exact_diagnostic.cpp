// Isolated SDK diagnostic overload. This target is not linked into VoxGleam.
#include "core/recording/windows_capture_exact_diagnostic.hpp"
#if defined(_WIN32) && defined(VOXGLEAM_COMPILE_WINDOWS_CAPTURE_EXACT_DIAGNOSTIC)
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <objidl.h>
#include <new>

namespace voxgleam::recording::windows_capture_exact_diagnostic {
namespace {
struct Release {template<class T> void operator()(T* value) const noexcept {if(value) value->Release();}};
template<class T> using Com=std::unique_ptr<T,Release>;

// Keep the callback agile and inert: it cannot deliver a selected device,
// perform audio operations, or cause a positive result on its own.
class Wake final : public IActivateAudioInterfaceCompletionHandler,public IAgileObject {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id,void** out) noexcept override {
        if(!out) return E_POINTER;
        *out=nullptr;
        if(IsEqualIID(id,__uuidof(IUnknown)) || IsEqualIID(id,__uuidof(IActivateAudioInterfaceCompletionHandler)))
            *out=static_cast<IActivateAudioInterfaceCompletionHandler*>(this);
        else if(IsEqualIID(id,__uuidof(IAgileObject))) *out=static_cast<IAgileObject*>(this);
        else return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() noexcept override {return ++refs_;}
    ULONG STDMETHODCALLTYPE Release() noexcept override {
        const auto n=--refs_;
        if(!n) delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE ActivateCompleted(IActivateAudioInterfaceAsyncOperation*) noexcept override {
        done_.store(true,std::memory_order_release);
        return S_OK;
    }
    [[nodiscard]] bool notified() const noexcept {return done_.load(std::memory_order_acquire);}
private:
    std::atomic<ULONG> refs_{1};
    std::atomic_bool done_{};
};

[[nodiscard]] Result unsuccessful(HRESULT hr) noexcept {
    if(hr==E_ACCESSDENIED) return Result::refused;
    if(hr==E_ABORT || hr==HRESULT_FROM_WIN32(ERROR_CANCELLED)) return Result::cancelled;
    return Result::failed;
}

class WindowsAttempt final : public detail::Attempt {
public:
    explicit WindowsAttempt(std::atomic_bool& processSlot) noexcept
        :slot_(processSlot),wake_(new(std::nothrow) Wake) {}

    template<class Validate>
    [[nodiscard]] bool submit(std::wstring_view path,decltype(&ActivateAudioInterfaceAsync) issue,
                              Validate&& validate) noexcept {
        static_assert(noexcept(validate()));
        if(!wake_ || path.empty() || !issue || slot_.exchange(true,std::memory_order_acq_rel)) return false;
        if(!validate()) {
            slot_.store(false,std::memory_order_release); // no OS call happened
            return false;
        }
        IActivateAudioInterfaceAsyncOperation* raw{};
        launch_=issue(path.data(),__uuidof(IAudioClient),nullptr,wake_.get(),&raw);
        // The owner retains this exact submitted operation. Nothing received
        // through the callback is queried, retained or used for identity.
        original_.reset(raw);
        return true;
    }

    [[nodiscard]] std::optional<Result> poll() noexcept override {
        if(!original_) {
            // Missing original cannot establish provenance or retirement.
            // conservatively leave the whole process slot latched.
            return unsuccessful(launch_);
        }
        if(!wake_->notified()) return {};
        HRESULT performed=E_UNEXPECTED;
        HRESULT retrieved=E_UNEXPECTED;
        Result result=Result::failed;
        {
            IUnknown* raw{};
            retrieved=original_->GetActivateResult(&performed,&raw);
            Com<IUnknown> value(raw);
            if(retrieved==E_ILLEGAL_METHOD_CALL) return {}; // original not ready
            if(launch_==S_OK && retrieved==S_OK && performed==S_OK && value) {
                void* client{};
                const auto identified=value->QueryInterface(__uuidof(IAudioClient),&client);
                const Com<IAudioClient> recognized(static_cast<IAudioClient*>(client));
                if(identified==S_OK && recognized) result=Result::requestedInterfaceReturnedAndReleased;
            } else {
                result=unsuccessful(launch_!=S_OK?launch_:retrieved!=S_OK?retrieved:performed);
            }
        } // release IAudioClient and original IUnknown before publication
        original_.reset();
        wake_.reset();
        if(retrieved==S_OK) slot_.store(false,std::memory_order_release);
        // If GetActivateResult itself failed, don't assume OS retirement. No
        // further attempts in this process until a deliberate process restart.
        return result;
    }
private:
    std::atomic_bool& slot_;
    Com<Wake> wake_;
    Com<IActivateAudioInterfaceAsyncOperation> original_;
    HRESULT launch_{E_UNEXPECTED};
};

std::atomic_bool nativeProcessSlot;
[[nodiscard]] bool sameForegroundSta(consent::Context scope) noexcept {
    const auto owner=reinterpret_cast<HWND>(static_cast<std::uintptr_t>(scope.window));
    APTTYPE apt{};
    APTTYPEQUALIFIER qualifier{};
    DWORD pid{};
    return scope.complete() && scope.application==GetCurrentProcessId() &&
           CoGetApartmentType(&apt,&qualifier)==S_OK && (apt==APTTYPE_STA || apt==APTTYPE_MAINSTA) &&
           owner && IsWindowVisible(owner) && GetAncestor(owner,GA_ROOT)==owner &&
           GetWindowThreadProcessId(owner,&pid)==GetCurrentThreadId() &&
           pid==GetCurrentProcessId() && GetForegroundWindow()==owner;
}
}

struct NativeTrial::Impl {detail::Trial<inventory::NativeSelection> owner;};
NativeTrial::NativeTrial() :impl_(std::make_unique<Impl>()) {}
NativeTrial::~NativeTrial()=default;
void NativeTrial::present(std::optional<Visit> visit) noexcept {impl_->owner.present(std::move(visit));}
std::optional<consent::Gesture> NativeTrial::beginAppRequest(bool explicitPress) {
    return impl_->owner.beginAppRequest(explicitPress);
}
bool NativeTrial::submitAppRequest(const consent::Gesture& click,void* ownerHwnd) noexcept try {
    if(!impl_->owner.matchesConsentWindow(reinterpret_cast<std::uintptr_t>(ownerHwnd))) return false;
    return impl_->owner.submitAppRequest(click,consent::developerPort(ownerHwnd));
} catch(...) {return false;}
bool NativeTrial::testSelectedOnExplicitAction(bool directPress) noexcept {
    return impl_->owner.testSelected(directPress,consent::completeNativeLocalReview,
        consent::nativeExactDiagnosticMonitorCurrent,
        [](const inventory::NativeSelection& exact,consent::Context scope,const auto& finalCheck)
            noexcept -> std::unique_ptr<detail::Attempt> {
            const auto path=exact.exact_.target_.pathForActivation();
            auto attempt=std::unique_ptr<WindowsAttempt>(new(std::nothrow) WindowsAttempt(nativeProcessSlot));
            if(!attempt || !attempt->submit(path,&ActivateAudioInterfaceAsync,[&]() noexcept {
                return sameForegroundSta(scope) && finalCheck() && exact.live();
            })) return {};
            return attempt;
        });
}
std::optional<Result> NativeTrial::poll() noexcept {
    return impl_->owner.poll(consent::recheckNativeExactDiagnostic);
}
bool NativeTrial::hasOutstanding() const noexcept {return impl_->owner.hasOutstanding();}
bool NativeTrial::canTestSelected() const noexcept {return impl_->owner.canTestSelected();}

#if defined(VOXGLEAM_TEST_WINDOWS_CAPTURE_EXACT_DIAGNOSTIC)
namespace verification {
namespace {
struct Evidence {int originalReads{}, callbackReads{}, clientRefs{}, clientReleased{}, unexpectedCalls{};};
class FakeClient final : public IAudioClient {
public:
    explicit FakeClient(Evidence& e) :e_(e) {++e_.clientRefs;}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id,void** out) noexcept override {
        if(IsEqualIID(id,__uuidof(IAudioClient)) || IsEqualIID(id,__uuidof(IUnknown))) {
            *out=static_cast<IAudioClient*>(this); AddRef(); return S_OK;
        }
        *out=nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() noexcept override {++e_.clientRefs;return ++refs_;}
    ULONG STDMETHODCALLTYPE Release() noexcept override {
        --e_.clientRefs;
        const auto n=--refs_;
        if(!n) {++e_.clientReleased;delete this;}
        return n;
    }
    HRESULT STDMETHODCALLTYPE Initialize(AUDCLNT_SHAREMODE,DWORD,REFERENCE_TIME,REFERENCE_TIME,
                                          const WAVEFORMATEX*,LPCGUID) noexcept override {return unexpected();}
    HRESULT STDMETHODCALLTYPE GetBufferSize(UINT32*) noexcept override {return unexpected();}
    HRESULT STDMETHODCALLTYPE GetStreamLatency(REFERENCE_TIME*) noexcept override {return unexpected();}
    HRESULT STDMETHODCALLTYPE GetCurrentPadding(UINT32*) noexcept override {return unexpected();}
    HRESULT STDMETHODCALLTYPE IsFormatSupported(AUDCLNT_SHAREMODE,const WAVEFORMATEX*,WAVEFORMATEX**) noexcept override {
        return unexpected();
    }
    HRESULT STDMETHODCALLTYPE GetMixFormat(WAVEFORMATEX**) noexcept override {return unexpected();}
    HRESULT STDMETHODCALLTYPE GetDevicePeriod(REFERENCE_TIME*,REFERENCE_TIME*) noexcept override {return unexpected();}
    HRESULT STDMETHODCALLTYPE Start() noexcept override {return unexpected();}
    HRESULT STDMETHODCALLTYPE Stop() noexcept override {return unexpected();}
    HRESULT STDMETHODCALLTYPE Reset() noexcept override {return unexpected();}
    HRESULT STDMETHODCALLTYPE SetEventHandle(HANDLE) noexcept override {return unexpected();}
    HRESULT STDMETHODCALLTYPE GetService(REFIID,void**) noexcept override {return unexpected();}
private:
    HRESULT unexpected() noexcept {++e_.unexpectedCalls;return E_NOTIMPL;}
    Evidence& e_;
    ULONG refs_{1};
};
class FakeOperation final : public IActivateAudioInterfaceAsyncOperation {
public:
    FakeOperation(Evidence& e,bool isOriginal) :e_(e),isOriginal_(isOriginal) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID,void** out) noexcept override {*out=nullptr;return E_NOINTERFACE;}
    ULONG STDMETHODCALLTYPE AddRef() noexcept override {return ++refs_;}
    ULONG STDMETHODCALLTYPE Release() noexcept override {const auto n=--refs_;if(!n) delete this;return n;}
    HRESULT STDMETHODCALLTYPE GetActivateResult(HRESULT* performed,IUnknown** result) noexcept override {
        *result=nullptr;
        if(!isOriginal_) {++e_.callbackReads;return E_FAIL;}
        if(++e_.originalReads==1) return E_ILLEGAL_METHOD_CALL;
        *performed=S_OK;
        *result=new(std::nothrow) FakeClient(e_);
        return *result?S_OK:E_OUTOFMEMORY;
    }
private:
    Evidence& e_;
    const bool isOriginal_;
    ULONG refs_{1};
};
thread_local Evidence* fixture{};
HRESULT WINAPI issueFixture(LPCWSTR exact,REFIID requested,PROPVARIANT* flags,
              IActivateAudioInterfaceCompletionHandler* handler,IActivateAudioInterfaceAsyncOperation** out) noexcept {
    *out=nullptr;
    if(!fixture || std::wstring_view(exact)!=L"synthetic-exact-device" ||
       !IsEqualIID(requested,__uuidof(IAudioClient)) || flags) return E_UNEXPECTED;
    const Com<IActivateAudioInterfaceAsyncOperation> wrong(new(std::nothrow) FakeOperation(*fixture,false));
    if(!wrong) return E_OUTOFMEMORY;
    // Adversarial synchronous and mismatched callback argument. A read
    // of it would not establish provenance and the fixture detects it.
    handler->ActivateCompleted(wrong.get());
    *out=new(std::nothrow) FakeOperation(*fixture,true);
    return *out?S_OK:E_OUTOFMEMORY;
}
HRESULT WINAPI issueMissingFixture(LPCWSTR,REFIID,PROPVARIANT*,
              IActivateAudioInterfaceCompletionHandler*,IActivateAudioInterfaceAsyncOperation** out) noexcept {
    *out=nullptr;return S_OK;
}
}
bool originalOperationFixture() noexcept {
    Evidence e;
    fixture=&e;
    std::atomic_bool slot{};
    WindowsAttempt discarded(slot);
    if(discarded.submit(L"synthetic-exact-device",&issueFixture,[]() noexcept{return false;}) || slot.load()) return false;
    WindowsAttempt original(slot);
    if(!original.submit(L"synthetic-exact-device",&issueFixture,[]() noexcept{return true;})) return false;
    WindowsAttempt duplicate(slot);
    if(duplicate.submit(L"synthetic-exact-device",&issueFixture,[]() noexcept{return true;})) return false;
    fixture=nullptr;
    if(original.poll() || !slot.load()) return false;
    if(original.poll()!=Result::requestedInterfaceReturnedAndReleased || slot.load() ||
       e.clientRefs || e.clientReleased!=1 || e.callbackReads || e.originalReads!=2 || e.unexpectedCalls) return false;
    WindowsAttempt missing(slot);
    return missing.submit(L"synthetic-exact-device",&issueMissingFixture,[]() noexcept{return true;}) &&
           missing.poll()==Result::failed && slot.load();
}
}
#endif
}
#endif
