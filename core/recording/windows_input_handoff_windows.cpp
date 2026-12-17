#include "core/recording/windows_input_handoff_windows.hpp"
#if defined(_WIN32) && defined(VOXGLEAM_ENABLE_WINDOWS_CAPTURE_HANDOFF) && VOXGLEAM_ENABLE_WINDOWS_CAPTURE_HANDOFF
#include <objidl.h>

namespace voxgleam::recording::windows_input_handoff {
namespace {
struct Release {void operator()(IUnknown* value) const noexcept {if (value) value->Release();}};
template<class T> using Com=std::unique_ptr<T,Release>;
struct ComCleanupThread {
    bool owns{};
    [[nodiscard]] bool ready() noexcept {
        APTTYPE type{};
        APTTYPEQUALIFIER qualifier{};
        const auto active=CoGetApartmentType(&type,&qualifier);
        if (SUCCEEDED(active)) return true;
        if (active!=CO_E_NOTINITIALIZED) return false;
        const auto init=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        owns=SUCCEEDED(init);
        return owns;
    }
    ~ComCleanupThread(){if (owns) CoUninitialize();}
};
[[nodiscard]] Com<IGlobalInterfaceTable> table() noexcept {
    void* p{};
    const auto hr=CoCreateInstance(CLSID_StdGlobalInterfaceTable,nullptr,CLSCTX_INPROC_SERVER,
                                  __uuidof(IGlobalInterfaceTable),&p);
    Com<IGlobalInterfaceTable> actual(static_cast<IGlobalInterfaceTable*>(p));
    if (FAILED(hr)) actual.reset();
    return actual;
}
class SystemCookies final : public CookieOwner {
public:
    SystemCookies() noexcept {
        // Registering callback is MTA. Keep that apartment alive until
        // cookie retirement even if its OS callback thread has finished.
        if (CoIncrementMTAUsage(&apartment_)!=S_OK) apartment_=nullptr;
    }
    ~SystemCookies() override {if (apartment_) (void)CoDecrementMTAUsage(apartment_);}
    [[nodiscard]] bool ready() const noexcept {return apartment_!=nullptr;}
    bool revoke(Cookie cookie) noexcept override {
        if (!cookie || !ready()) return false;
        ComCleanupThread com;
        if (!com.ready()) return false;
        const auto git=table();
        return git && git->RevokeInterfaceFromGlobal(static_cast<DWORD>(cookie))==S_OK;
    }
private:
    CO_MTA_USAGE_COOKIE apartment_{};
};
bool actualSystemStore(const Broker& b) noexcept {
    const auto* system=dynamic_cast<const SystemCookies*>(b.cookieOwner());
    return system && system->ready();
}
Finish failure(HRESULT hr) noexcept {
    if (hr==E_ACCESSDENIED) return Finish::denied;
    if (hr==HRESULT_FROM_WIN32(ERROR_CANCELLED) || hr==E_ABORT) return Finish::discarded;
    return Finish::failed;
}
class Completion final : public IActivateAudioInterfaceCompletionHandler,public IAgileObject {
public:
    Completion(std::shared_ptr<Broker> broker,Offer same) noexcept
        :broker_(std::move(broker)),offer_(std::move(same)) {}
    [[nodiscard]] std::wstring_view path() const noexcept {return offer_.target.pathForActivation();}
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
    HRESULT STDMETHODCALLTYPE ActivateCompleted(IActivateAudioInterfaceAsyncOperation* operation) noexcept override {
        if (reported_.exchange(true)) return S_OK;
        Cookie held{};
        Evidence evidence;
        Finish outcome=Finish::failed;
        try {
            // Use ONLY the interface returned by this private exact request,
            // never a new activation from an ID or a supplied ready flag.
            HRESULT activation=E_FAIL;
            IUnknown* u{};
            const auto get=operation?operation->GetActivateResult(&activation,&u):E_POINTER;
            {
                const Com<IUnknown> returned(u);
                if (FAILED(get) || FAILED(activation)) outcome=failure(FAILED(get)?get:activation);
                else if (returned) {
                    evidence=broker_->permission(offer_);
                    if (!broker_->mayRegister(offer_.nonce,evidence))
                        outcome=evidence.access==Access::denied?Finish::denied:Finish::unavailable;
                    else {
                        void* pointer{};
                        const auto qi=returned->QueryInterface(__uuidof(IAudioClient),&pointer);
                        in::ExactClient actual(static_cast<IAudioClient*>(pointer));
                        const auto git=table();
                        DWORD rawCookie{};
                        if (SUCCEEDED(qi) && actual && git &&
                            git->RegisterInterfaceInGlobal(actual.get(),__uuidof(IAudioClient),&rawCookie)==S_OK &&
                            rawCookie) {
                            static_assert(sizeof(DWORD)==sizeof(Cookie));
                            held=static_cast<Cookie>(rawCookie);
                        }
                    }
                }
            } // apartment-local COM references released before ownership reply
            broker_->completeActivation(offer_.nonce,held,evidence,outcome);
            return S_OK;
        } catch (...) {
            try {broker_->completeActivation(offer_.nonce,held,evidence,Finish::failed);}
            catch (...) {if (held) (void)SystemCookies{}.revoke(held);}
            return E_FAIL;
        }
    }
private:
    std::atomic<ULONG> refs_{1};
    std::atomic_bool reported_{false};
    const std::shared_ptr<Broker> broker_;
    const Offer offer_;
};
}

std::shared_ptr<CookieOwner> systemCookieOwner() {
    auto keepalive=std::make_shared<SystemCookies>();
    // Candidate-only COM apartment hold; no audio capability or endpoint call.
    return keepalive->ready()?std::move(keepalive):nullptr;
}

bool requestExactAuthorization(std::shared_ptr<Broker> broker,Id id) noexcept {
    if (!broker || !actualSystemStore(*broker)) return false;
    bool owned=false;
    try {
        auto exact=broker->claimActivation(id);
        if (!exact) return false;
        owned=true;
        APTTYPE type{};
        APTTYPEQUALIFIER qualifier{};
        DWORD foregroundProcess{};
        const HWND foreground=GetForegroundWindow();
        const auto windowThread=foreground?GetWindowThreadProcessId(foreground,&foregroundProcess):0;
        if (FAILED(CoGetApartmentType(&type,&qualifier)) || (type!=APTTYPE_STA && type!=APTTYPE_MAINSTA) ||
            foregroundProcess!=GetCurrentProcessId() || windowThread!=GetCurrentThreadId()) {
            broker->completeActivation(id,0,{},Finish::unavailable);
            return false;
        }
        auto* handler=new Completion(broker,std::move(*exact));
        const Com<IActivateAudioInterfaceCompletionHandler> own(handler);
        const auto path=handler->path();
        if (path.empty() || !broker->maySubmit(id)) {
            broker->completeActivation(id,0,{},Finish::expired);
            return false;
        }
        IActivateAudioInterfaceAsyncOperation* rawOp{};
        const auto hr=ActivateAudioInterfaceAsync(path.data(),__uuidof(IAudioClient),nullptr,handler,&rawOp);
        const Com<IActivateAudioInterfaceAsyncOperation> operation(rawOp);
        if (FAILED(hr) || !operation) {
            broker->completeActivation(id,0,{},failure(FAILED(hr)?hr:E_UNEXPECTED));
            return false;
        }
        return true;
    } catch (...) {
        if (owned) { try {broker->completeActivation(id,0,{},Finish::failed);} catch (...) {} }
        return false;
    }
}

std::optional<InputForStart> takeForExplicitStart(std::shared_ptr<Broker> broker,Id id,bool explicitStart) noexcept {
    if (!broker || !explicitStart || !actualSystemStore(*broker)) return {};
    APTTYPE type{};
    APTTYPEQUALIFIER qualifier{};
    if (FAILED(CoGetApartmentType(&type,&qualifier)) || type!=APTTYPE_MTA) return {};
    std::optional<Transfer> ticket;
    bool cookieRetired=false;
    bool issued=false;
    try {
        ticket=broker->claimStart(id,true);
        if (!ticket) return {};
        const auto git=table();
        void* resolved{};
        const auto found=git?git->GetInterfaceFromGlobal(static_cast<DWORD>(ticket->exactCookie),
                                   __uuidof(IAudioClient),&resolved):E_UNEXPECTED;
        in::ExactClient client(static_cast<IAudioClient*>(resolved));
        // Revoke global storage before giving a sole local COM reference
        // to the capture worker. Release the actual interface on any fault.
        cookieRetired=git && git->RevokeInterfaceFromGlobal(static_cast<DWORD>(ticket->exactCookie))==S_OK;
        auto grant=broker->completeStart(*ticket,SUCCEEDED(found) && bool(client),cookieRetired);
        if (!grant) return {};
        issued=true;
        const auto& offer=grant->sameOffer;
        const in::AuthorizedIdentity receipt{offer.target.pathForActivation(),offer.nonce,
            offer.input.catalog,offer.input.incarnation,true,true};
        auto input=in::adoptAuthorizedClient(std::move(client),offer.target,receipt,*grant->currentAccess);
        if (!input) {
            // No capture initialization occurred; the marshaled reference
            // and adoption's sole local COM pointer have both been released.
            (void)broker->closedIssued(id,raw::Drain::closedAndDrained);
            return {};
        }
        return InputForStart{std::move(broker),std::move(*grant),std::move(input)};
    } catch(...) {
        try {
            if (issued) (void)broker->closedIssued(id,raw::Drain::closedAndDrained); // no I/O call site here
            else if (ticket) (void)broker->completeStart(*ticket,false,cookieRetired);
        } catch (...) {}
        return {};
    }
}
}
#endif
