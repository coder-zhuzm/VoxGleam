#include "core/recording/windows_input_handoff_windows.hpp"
#if defined(_WIN32) && defined(VOXGLEAM_ENABLE_WINDOWS_CAPTURE_HANDOFF) && VOXGLEAM_ENABLE_WINDOWS_CAPTURE_HANDOFF
#include <objidl.h>
#if defined(VOXGLEAM_ENABLE_WINDOWS_CAPTURE_REVIEW_LOAN) && VOXGLEAM_ENABLE_WINDOWS_CAPTURE_REVIEW_LOAN
#include "core/recording/windows_capture_format_probe_windows.hpp"
#endif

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
            if (held) {
                // Registration is an out-of-lock COM call. Check again after
                // it, so changed consent retires the cookie instead of lending it.
                evidence=broker_->permission(offer_);
                if (!broker_->mayRegister(offer_.nonce,evidence))
                    outcome=evidence.access==Access::denied?Finish::denied:Finish::expired;
            }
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
        if (path.empty() || !broker->maySubmit(id) || GetForegroundWindow()!=foreground) {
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
#if defined(VOXGLEAM_ENABLE_WINDOWS_CAPTURE_REVIEW_LOAN) && VOXGLEAM_ENABLE_WINDOWS_CAPTURE_REVIEW_LOAN
namespace {
namespace f=windows_capture_format;
[[nodiscard]] bool inMta() noexcept {
    APTTYPE kind{};
    APTTYPEQUALIFIER qualifier{};
    return CoGetApartmentType(&kind,&qualifier)==S_OK && kind==APTTYPE_MTA;
}
[[nodiscard]] in::ExactClient resolveOnly(IGlobalInterfaceTable& git,Cookie cookie) noexcept {
    void* raw{};
    const auto hr=git.GetInterfaceFromGlobal(static_cast<DWORD>(cookie),__uuidof(IAudioClient),&raw);
    in::ExactClient exact(static_cast<IAudioClient*>(raw));
    if (hr!=S_OK) exact.reset();
    return exact;
}
class LoanBinding final : public f::RetainedOwner {
public:
    LoanBinding(Broker& b,const ReviewLoan& work,IAudioClient& exact) noexcept
        :broker_(b),work_(work),client_(exact) {}
    f::Current inspectBinding() const noexcept override {
        if (!valid()) return {};
        const auto& offer=work_.held.sameOffer;
        return {offer.target.pathForActivation(),offer.nonce,offer.input.catalog,offer.input.incarnation,
                offer.nonce,work_.view,true,true};
    }
    IAudioClient* exactUninitializedClient() const noexcept override {
        return valid()?&client_:nullptr;
    }
private:
    [[nodiscard]] bool valid() const noexcept {
        try { return inMta() && broker_.loanCurrent(work_); } catch (...) {return false;}
    }
    Broker& broker_;
    const ReviewLoan& work_;
    IAudioClient& client_;
};
class LoanPolicy final : public PermissionSource {
public:
    explicit LoanPolicy(Broker& b) noexcept:broker_(b) {}
    Evidence read(const Offer& offer) noexcept override {return broker_.permission(offer);}
private:
    Broker& broker_;
};
[[nodiscard]] std::optional<ReviewFormat> readExact(Broker& broker,const ReviewLoan& work,IAudioClient& local) {
    LoanBinding binding(broker,work,local);
    auto reader=f::makeWindowsFormatReader(binding);
    if (!reader) return {};
    LoanPolicy privacy(broker);
    f::Probe probe(*reader,Lease{work.held.sameOffer,work.scopedPermission},privacy,
                   work.policyRevision,work.held.sameOffer.nonce,true);
    // No fake grant and no Record call. Probe reads GetMixFormat only from
    // this already-held apartment-local reference, with before/after checks.
    const auto result=probe.review({work.gesture,work.view,true});
    if (result.status!=f::Status::ready || !result.proof) return {};
    const auto& mix=result.proof->format;
    return ReviewFormat{mix.rate,mix.channels,mix.channelMask};
}
}
std::optional<FormatReview> reviewExactInputFormat(std::shared_ptr<Broker> broker,Id id,ReviewAction action) noexcept {
    if (!action.explicitPress || !broker || !actualSystemStore(*broker) || !inMta()) return {};
    std::optional<ReviewLoan> task;
    std::optional<ReviewFormat> read;
    try {
        task=broker->claimReview(id,action);
        if (!task) return {};
        const auto git=table();
        if (git && broker->loanCurrent(*task)) {
            auto same=resolveOnly(*git,task->held.exactCookie);
            if (same) read=readExact(*broker,*task,*same);
        } // release this MTA's reference before completing the read or revoking
    } catch(...) {}
    if (!task) return {};
    try {return broker->completeReview(*task,read);} catch(...) {return {};}
}
std::optional<InputForStart> takeReviewedInputForStart(std::shared_ptr<Broker> broker,Id id,
                ReviewAction action,Id reviewGesture,std::optional<unsigned> channel) noexcept {
    if (!action.explicitPress || !broker || !actualSystemStore(*broker) || !inMta()) return {};
    std::optional<ReviewedStart> start;
    bool cookieRetired=false,issued=false;
    try {
        start=broker->claimReviewedStart(id,action,reviewGesture,channel);
        if (!start) return {};
        const auto git=table();
        auto exact=git && broker->loanCurrent(start->inspect)
            ? resolveOnly(*git,start->exact.exactCookie) : in::ExactClient{};
        std::optional<ReviewFormat> finalFormat;
        if (exact) {
            // Separate positive Start press. Re-read exactly the same COM
            // object through its unchanged GIT cookie; no re-activation.
            try {finalFormat=readExact(*broker,start->inspect,*exact);} catch (...) {}
        }
        if (!finalFormat || *finalFormat!=start->expected) exact.reset();
        cookieRetired=git && git->RevokeInterfaceFromGlobal(static_cast<DWORD>(start->exact.exactCookie))==S_OK;
        auto grant=broker->completeStart(start->exact,bool(exact),cookieRetired);
        if (!grant) {
            exact.reset(); // proof before admitting a new owner/activation
            (void)broker->rejectedStartReturned(start->exact);
            return {};
        }
        issued=true;
        const auto& offer=grant->sameOffer;
        const in::AuthorizedIdentity identity{offer.target.pathForActivation(),offer.nonce,
            offer.input.catalog,offer.input.incarnation,true,true};
        auto input=in::adoptAuthorizedClient(std::move(exact),offer.target,identity,*grant->currentAccess);
        if (!input) {
            (void)broker->closedIssued(id,raw::Drain::closedAndDrained);
            return {};
        }
        // This remains on the same entered MTA and no audio IO happened.
        return InputForStart{std::move(broker),std::move(*grant),std::move(input)};
    } catch(...) {
        try {
            if (issued) (void)broker->closedIssued(id,raw::Drain::closedAndDrained);
            else if (start) {
                (void)broker->completeStart(start->exact,false,cookieRetired);
                (void)broker->rejectedStartReturned(start->exact);
            }
        } catch(...) {}
        return {};
    }
}
#endif

}
#endif
