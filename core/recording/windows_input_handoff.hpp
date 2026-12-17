#pragma once
#include "core/recording/windows_input_transport.hpp"
#include <mutex>

namespace voxgleam::recording::windows_input_handoff {
namespace act=mic_activation;
namespace raw=raw_input;
namespace in=windows_input_transport;
using Access=wasapi_raw::Access;
using Id=raw::Id;
using Cookie=std::uint32_t; // neutral identifier; not an apartment pointer

struct Offer {
    Id nonce{};
    act::Target target;
    raw::Choice input; // exact same logical registration; not inferred from a string
};
struct Evidence {
    Id attempt{},catalog{},incarnation{},policyRevision{};
    Access access{Access::unknown};
};
[[nodiscard]] inline bool verifies(const Offer& selected,const Evidence& e) noexcept {
    return selected.target.active() && selected.nonce && selected.nonce==e.attempt &&
           selected.input.catalog==e.catalog && selected.input.incarnation==e.incarnation &&
           e.policyRevision && e.access==Access::allowed;
}
class PermissionSource {
public:
    virtual ~PermissionSource()=default;
    // Trusted, nonprompting platform provider. Must NOT translate HRESULT
    // success, device metadata/enumeration, registry heuristics, application
    // checkbox or mere interface existence into Access::allowed.
    [[nodiscard]] virtual Evidence read(const Offer&) noexcept=0;
};
class CookieOwner {
public:
    virtual ~CookieOwner()=default;
    [[nodiscard]] virtual bool revoke(Cookie) noexcept=0;
};
enum class Phase { idle, waiting, opening, ready, taking, issued, retiring, quarantined };
enum class Finish { none, handedOff, denied, unavailable, discarded, expired, failed, uncertain };
struct Transfer {
    Offer sameOffer;
    Cookie exactCookie{};
};
struct Lease {
    Offer sameOffer;
    std::shared_ptr<std::atomic<Access>> currentAccess;
};

// One native activation / route at a time. Mutex never covers OS calls or
// driver buffer work. Locked state includes a cancelled request until the
// native callback explicitly completes; no timer manufactures retirement.
class Broker final {
public:
    Broker(std::shared_ptr<CookieOwner> cookies,std::shared_ptr<PermissionSource> privacy,
           bool enabledCandidate=false) noexcept
        :cookies_(std::move(cookies)),privacy_(std::move(privacy)),enabled_(enabledCandidate) {}
    ~Broker() {
        if (relay_) relay_->store(Access::denied);
        // Last reference can be UI or callback. CookieOwner handles COM on
        // its caller, never releases un-marshaled pointers from this object.
        if (cookie_ && cookies_) (void)cookies_->revoke(cookie_);
    }
    Broker(const Broker&)=delete;
    Broker& operator=(const Broker&)=delete;

    [[nodiscard]] Id begin(act::Target selected,raw::Choice choice,bool explicitAuthorization) {
        std::scoped_lock lock(mutex_);
        if (!enabled_ || !cookies_ || !privacy_ || !explicitAuthorization || !selected.active() ||
            !choice.input || !choice.catalog || !choice.incarnation || phase_!=Phase::idle ||
            nonce_==std::numeric_limits<Id>::max()) return 0;
        offer_=Offer{++nonce_,std::move(selected),choice};
        phase_=Phase::waiting;
        last_=Finish::none;
        return nonce_;
    }
    [[nodiscard]] std::optional<Offer> claimActivation(Id id) {
        std::scoped_lock lock(mutex_);
        if (!current(id) || phase_!=Phase::waiting || !offer_->target.active()) return {};
        auto chosen=offer_;
        phase_=Phase::opening;
        return chosen;
    }
    [[nodiscard]] bool maySubmit(Id id) {
        std::scoped_lock lock(mutex_);
        return current(id) && phase_==Phase::opening && !cancelled_ && offer_->target.active();
    }
    [[nodiscard]] const CookieOwner* cookieOwner() const noexcept { return cookies_.get(); }
    [[nodiscard]] Evidence permission(const Offer& o) const noexcept {
        return privacy_?privacy_->read(o):Evidence{};
    }
    [[nodiscard]] bool mayRegister(Id id,const Evidence& fresh) {
        std::scoped_lock lock(mutex_);
        return current(id) && phase_==Phase::opening && !cancelled_ && verifies(*offer_,fresh);
    }

    // Only the completion-handler owner supplies a cookie registered from
    // this callback's actual IAudioClient. If acceptance fails, revoke it
    // before making any other attempt available.
    void completeActivation(Id id,Cookie acquired,Evidence allowed,Finish result) {
        bool scrub=false;
        bool tracked=false;
        {
            std::scoped_lock lock(mutex_);
            if (!current(id) || phase_!=Phase::opening) {
                scrub=acquired && acquired!=cookie_; // stale native producer owns cleanup, never replaces current state
            } else if (acquired && !cancelled_ && verifies(*offer_,allowed)) {
                cookie_=acquired;
                permissionRevision_=allowed.policyRevision;
                phase_=Phase::ready;
            } else {
                last_=cancelled_ || !offer_->target.active()?Finish::discarded:result;
                if (acquired) {cookie_=acquired; phase_=Phase::retiring; scrub=tracked=true;}
                else finishLocked();
            }
        }
        if (scrub) {
            const bool retired=cookies_ && cookies_->revoke(acquired);
            if (tracked) retireReply(id,acquired,retired);
        }
    }

    // No Start on permission completion. The owner calls this when a
    // *different* user Start action names the current capture receipt.
    [[nodiscard]] std::optional<Transfer> claimStart(Id id,bool explicitStart) {
        std::optional<Offer> observed;
        {
            std::scoped_lock lock(mutex_);
            if (!explicitStart || !current(id) || phase_!=Phase::ready || cancelled_) return {};
            observed=offer_;
        }
        const auto fresh=permission(*observed);
        std::optional<Transfer> launch;
        Cookie discard{};
        {
            std::scoped_lock lock(mutex_);
            if (!current(id) || phase_!=Phase::ready || cancelled_) return {};
            if (!verifies(*offer_,fresh) || fresh.policyRevision!=permissionRevision_) {
                last_=fresh.access==Access::denied?Finish::denied:Finish::expired;
                phase_=Phase::retiring;
                discard=cookie_;
            } else {
                launch=Transfer{*offer_,cookie_};
                phase_=Phase::taking;
            }
        }
        if (discard) retireReply(id,discard,cookies_->revoke(discard));
        return launch;
    }

    // The native worker resolved the exact cookie and already attempted to
    // revoke it. Always reject delivery if retirement could not be proved.
    [[nodiscard]] std::optional<Lease> completeStart(const Transfer& taken,bool resolved,bool retired) {
        const auto latest=permission(taken.sameOffer);
        std::scoped_lock lock(mutex_);
        if (!current(taken.sameOffer.nonce) || phase_!=Phase::taking || cookie_!=taken.exactCookie) return {};
        if (!retired) {
            phase_=Phase::quarantined;
            last_=Finish::uncertain;
            return {};
        }
        cookie_=0;
        if (cancelled_ || !resolved || !verifies(*offer_,latest) || latest.policyRevision!=permissionRevision_) {
            last_=cancelled_?Finish::discarded:!resolved?Finish::failed:Finish::expired;
            finishLocked();
            return {};
        }
        try {
            auto state=std::make_shared<std::atomic<Access>>(Access::allowed);
            auto result=Lease{*offer_,state};
            relay_=std::move(state);
            phase_=Phase::issued;
            last_=Finish::handedOff;
            return result;
        } catch (...) {
            last_=Finish::failed;
            finishLocked();
            return {};
        }
    }

    void cancel(Id id) {
        Cookie scrub{};
        {
            std::scoped_lock lock(mutex_);
            if (!current(id)) return;
            cancelled_=true;
            if (relay_) relay_->store(Access::denied);
            switch (phase_) {
                case Phase::waiting: last_=Finish::discarded; finishLocked(); break;
                case Phase::ready: last_=Finish::discarded; phase_=Phase::retiring; scrub=cookie_; break;
                default: break; // opening/taking/issued must settle their owner
            }
        }
        if (scrub) retireReply(id,scrub,cookies_->revoke(scrub));
    }

    // Forward platform access or topology events immediately; old callbacks
    // must not invalidate a new route and regained grants never auto-resume.
    void observe(Id id,Evidence observation) {
        bool revoke=false;
        {
            std::scoped_lock lock(mutex_);
            if (!current(id)) return;
            const bool invalid=!verifies(*offer_,observation) ||
                (permissionRevision_ && permissionRevision_!=observation.policyRevision);
            if (invalid) {
                cancelled_=true;
                if (relay_) relay_->store(Access::denied);
            }
            revoke=invalid;
        }
        if (revoke) cancel(id);
    }
    // Only the actual transport owner gives this ack, never an OS prompt,
    // user preference, timeout or a writer diagnostic. Unknown stays held.
    [[nodiscard]] bool closedIssued(Id id,raw::Drain native) {
        std::scoped_lock lock(mutex_);
        if (!current(id) || phase_!=Phase::issued || native!=raw::Drain::closedAndDrained) return false;
        if (relay_) relay_->store(Access::denied);
        finishLocked();
        return true;
    }
    [[nodiscard]] Phase phase() const {std::scoped_lock lock(mutex_); return phase_;}
    [[nodiscard]] Finish last() const {std::scoped_lock lock(mutex_); return last_;}

private:
    [[nodiscard]] bool current(Id id) const noexcept {return id && offer_ && offer_->nonce==id;}
    void finishLocked() noexcept {
        offer_.reset(); relay_.reset(); cookie_=0; permissionRevision_=0; cancelled_=false; phase_=Phase::idle;
    }
    void retireReply(Id id,Cookie c,bool retired) {
        std::scoped_lock lock(mutex_);
        if (!current(id) || phase_!=Phase::retiring || c!=cookie_) return;
        if (retired) finishLocked();
        else {phase_=Phase::quarantined; last_=Finish::uncertain;}
    }

    const std::shared_ptr<CookieOwner> cookies_;
    const std::shared_ptr<PermissionSource> privacy_;
    const bool enabled_;
    mutable std::mutex mutex_;
    Id nonce_{},permissionRevision_{};
    Cookie cookie_{};
    std::optional<Offer> offer_;
    std::shared_ptr<std::atomic<Access>> relay_;
    bool cancelled_{};
    Phase phase_{Phase::idle};
    Finish last_{Finish::none};
};
}
