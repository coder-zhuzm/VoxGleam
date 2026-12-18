#pragma once
#if defined(_WIN32) && defined(VOXGLEAM_COMPILE_WINDOWS_CAPTURE_EXACT_DIAGNOSTIC)
#include "core/recording/windows_capture_bound_local_review.hpp"

namespace voxgleam::recording::windows_capture_exact_diagnostic {
namespace binding=windows_capture_bound_local_review;
namespace consent=binding::consent;
namespace inventory=binding::inventory;

// A redacted diagnostic only. This means the exact Windows request
// returned an audio client and the application released all its references
// to that client, NOT independently verified hardware identity, a device
// permission, an audio stream, or authority for a subsequent request.
enum class Result { requestedInterfaceReturnedAndReleased, refused, cancelled, failed, expired };

namespace detail {
class Attempt {
public:
    virtual ~Attempt()=default;
    // Engaged only when the diagnostic's client references have retired.
    [[nodiscard]] virtual std::optional<Result> poll() noexcept=0;
};

template<class Selection>
class Trial final {
    using Review=binding::detail::BoundLocalReview<Selection>;
public:
    using Visit=typename Review::Visit;
    explicit Trial(consent::ReadClock clock=&std::chrono::steady_clock::now)
        :owner_(binding::detail::caller()),now_(clock?clock:&std::chrono::steady_clock::now),view_(now_) {}
    void present(std::optional<Visit> next) noexcept {view_.present(std::move(next));}
    [[nodiscard]] std::optional<consent::Gesture> beginAppRequest(bool explicitPress) {
        if(!owner() || inCall_ || pending_) return {};
        return view_.beginRequest(explicitPress);
    }
    [[nodiscard]] bool submitAppRequest(const consent::Gesture& click,std::unique_ptr<consent::Port> port) noexcept {
        if(!owner() || inCall_ || pending_) return false;
        // The SDK can reenter during Port::start. Never report a retired
        // trial in that interval, even before the Ledger has a pending slot.
        CallFrame guard(inCall_);
        return view_.submitRequest(click,std::move(port));
    }
    // A failed owner/in-call observation is not evidence of retirement.
    [[nodiscard]] bool hasOutstanding() const noexcept {
        if(!owner() || inCall_) return true;
        const auto phase=view_.consentPhase();
        return pending_ || phase==consent::Phase::waiting || phase==consent::Phase::retiring;
    }
    // Eligibility to do a fresh check, NOT an app or device grant.
    [[nodiscard]] bool canTestSelected() const noexcept {
        return owner() && !inCall_ && !pending_ && view_.currentBound() &&
               view_.consentPhase()==consent::Phase::eligibleForRead;
    }
    [[nodiscard]] bool matchesConsentWindow(std::uintptr_t hwnd) const noexcept {
        const auto exact=view_.currentBound();
        return exact && hwnd && exact->scope.window==hwnd;
    }
    // A distinct, direct owner action. Does not accept cached status, a
    // fabricated approval, or an externally supplied second-click token.
    template<class Read,class Monitor,class Submit>
    [[nodiscard]] bool testSelected(bool directPress,Read&& read,Monitor&& monitor,Submit&& submit) noexcept try {
        if(!owner() || inCall_ || pending_ || !directPress) return false;
        CallFrame guard(inCall_);
        const auto exact=view_.currentBound();
        if(!exact) return false;
        const auto began=now_();
        const auto action=view_.beginReview(true);
        if(!action || view_.finishReview(*action,read)!=consent::LocalReviewResult::appAllowedNow ||
           view_.currentBound()!=exact || !within(began,std::chrono::milliseconds(750))) return false;
        // The typed submitter performs its last non-pumping check on this
        // same row. A later topology notification can retire any outcome,
        // but cannot retroactively retract an already issued OS call.
        const auto finalCheck=[&]() noexcept {
            return view_.recheck(exact,monitor) && within(began,std::chrono::milliseconds(750));
        };
        static_assert(noexcept(submit(std::declval<const Selection&>(),consent::Context{},finalCheck)));
        auto pending=submit(exact->row,exact->scope,finalCheck);
        if(!pending) return false;
        started_=began;
        pending_=std::move(pending);
        exact_=exact;
        delivered_=false;
        return true;
    } catch(...) {return false;}

    // Poll is read/retire only. Even after leave, time out or a change the
    // OS attempt is not treated as cancelled or retried automatically.
    template<class Recheck>
    [[nodiscard]] std::optional<Result> poll(Recheck&& recheck) noexcept {
        if(!owner() || inCall_) return {};
        CallFrame guard(inCall_);
        view_.tick();
        if(!pending_) return {};
        const auto result=pending_->poll();
        if(result) pending_.reset();
        if(delivered_ || view_.currentBound()!=exact_) {
            if(!pending_) exact_.reset();
            return {};
        }
        if(!within(started_,std::chrono::seconds(10))) {
            delivered_=true;
            if(!pending_) exact_.reset();
            return Result::expired;
        }
        if(!result) return {};
        auto retained=std::move(exact_);
        delivered_=true;
        if(!view_.recheck(retained,recheck) || !within(started_,std::chrono::seconds(10))) return {};
        return result;
    }
private:
    struct CallFrame {
        explicit CallFrame(bool& flag) noexcept :flag_(flag) {flag_=true;}
        ~CallFrame() {flag_=false;}
        bool& flag_;
    };
    [[nodiscard]] bool owner() const noexcept try {return binding::detail::caller()==owner_;}
        catch(...) {return false;}
    template<class Duration> [[nodiscard]] bool within(consent::Time start,Duration age) const noexcept {
        const auto now=now_();
        return now>=start && now-start<age;
    }
    const binding::detail::Owner owner_;
    const consent::ReadClock now_;
    Review view_;
    std::unique_ptr<Attempt> pending_;
    typename Review::RetainedVisit exact_;
    consent::Time started_{};
    bool inCall_{},delivered_{};
};
}

// For a separate compile-only developer profile, never normal app startup.
// Bind to the GUI owner STA and keep it alive there through retirement;
// present(nullopt) on focus loss, leave, cancellation or window destruction.
// Call testSelectedOnExplicitAction only in the *distinct* local control,
// explicitly disclosing that Windows may ask permission, but no audio is read.
class NativeTrial final {
public:
    using Visit=detail::Trial<inventory::NativeSelection>::Visit;
    NativeTrial();
    ~NativeTrial();
    NativeTrial(const NativeTrial&)=delete;
    NativeTrial& operator=(const NativeTrial&)=delete;
    void present(std::optional<Visit>) noexcept;
    [[nodiscard]] std::optional<consent::Gesture> beginAppRequest(bool explicitPress);
    [[nodiscard]] bool submitAppRequest(const consent::Gesture&,void* ownerHwnd) noexcept;
    [[nodiscard]] bool testSelectedOnExplicitAction(bool directPress) noexcept;
    [[nodiscard]] std::optional<Result> poll() noexcept;
    [[nodiscard]] bool hasOutstanding() const noexcept;
    [[nodiscard]] bool canTestSelected() const noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
#if defined(VOXGLEAM_TEST_WINDOWS_CAPTURE_EXACT_DIAGNOSTIC)
namespace verification {
// Internal ABI fixture only, no Windows inventory, consent or audio API.
[[nodiscard]] bool originalOperationFixture() noexcept;
}
#endif
}
#endif
