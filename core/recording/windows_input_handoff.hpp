#pragma once
#include "core/recording/windows_input_transport.hpp"
#include <bit>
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
enum class Phase { idle, waiting, opening, ready, reviewing, reviewed, taking, returning, issued, retiring, quarantined };
enum class Finish { none, handedOff, denied, unavailable, discarded, expired, failed, uncertain };
struct Transfer {
    Offer sameOffer;
    Cookie exactCookie{};
    Id reviewGesture{}; // 0 for the original (non-review) contract
};
struct Lease {
    Offer sameOffer;
    std::shared_ptr<std::atomic<Access>> currentAccess;
};


// Metadata only. No fields identify a Windows device or convey permission.
// The verified native reader has already required shared Float32 and exact
// byte layout. Rate, channel count and mask determine that normalized format.
struct ReviewFormat {
    unsigned rate{},channels{};
    std::uint32_t mask{};
    [[nodiscard]] bool valid() const noexcept {
        return (rate==44100 || rate==48000) && channels && channels<=32 &&
               mask && !(mask&~0x3ffffu) && static_cast<unsigned>(std::popcount(mask))==channels;
    }
    friend bool operator==(const ReviewFormat&,const ReviewFormat&)=default;
};
struct ReviewAction { Id gesture{},view{}; bool explicitPress{}; };
struct FormatReview { Id gesture{},view{}; ReviewFormat format; };
enum class ReviewMode { disabled, required };
struct ReviewLoan {
    Transfer held;
    Id policyRevision{},gesture{},view{};
    std::shared_ptr<std::atomic<Access>> scopedPermission;
};
struct ReviewedStart {
    Transfer exact;
    ReviewLoan inspect;
    ReviewFormat expected;
};

// One native activation / route at a time. Mutex never covers OS calls or
// driver buffer work. Locked state includes a cancelled request until the
// native callback explicitly completes; no timer manufactures retirement.
class Broker final {
public:
    Broker(std::shared_ptr<CookieOwner> cookies,std::shared_ptr<PermissionSource> privacy,
           bool enabledCandidate=false,ReviewMode review=ReviewMode::disabled) noexcept
        :cookies_(std::move(cookies)),privacy_(std::move(privacy)),
         enabled_(enabledCandidate),reviewRequired_(review==ReviewMode::required) {}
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


    // Only the native transport authority calls these loan methods, following
    // UI gestures on its owner thread. No caller may reinterpret a loan as a
    // usable audio handle. At most one GIT borrow can be outstanding.
    [[nodiscard]] std::optional<ReviewLoan> claimReview(Id id,ReviewAction press) {
        if (!reviewRequired_ || !validPress(press)) return {};
        const auto actor=threadOwner();
        std::optional<Offer> observed;
        {
            std::scoped_lock lock(mutex_);
            if (!canReview(id,press,actor)) return {};
            observed=offer_;
        }
        const auto fresh=permission(*observed);
        std::optional<ReviewLoan> loan;
        Cookie discard{};
        {
            std::scoped_lock lock(mutex_);
            if (!canReview(id,press,actor)) return {};
            if (!stillAuthorized(fresh)) discard=beginRetire(fresh);
            else {
                auto scope=std::make_shared<std::atomic<Access>>(Access::allowed);
                loan=ReviewLoan{Transfer{*offer_,cookie_,press.gesture},
                                permissionRevision_,press.gesture,press.view,scope};
                startLoan(press,actor,std::move(scope),Phase::reviewing);
                reviewed_.reset();
            }
        }
        if (discard) retireReply(id,discard,cookies_->revoke(discard));
        return loan;
    }

    [[nodiscard]] bool loanCurrent(const ReviewLoan& work) {
        std::scoped_lock lock(mutex_);
        return sameLoan(work) && !cancelled_ && offer_->target.active() &&
            (phase_==Phase::reviewing || phase_==Phase::taking);
    }

    // Owner calls after any local COM reference has already been released.
    // An unreadable/rejected format is not a retained grant or Start.
    [[nodiscard]] std::optional<FormatReview> completeReview(const ReviewLoan& work,
                                             std::optional<ReviewFormat> format) {
        const auto fresh=permission(work.held.sameOffer);
        std::optional<FormatReview> approved;
        Cookie discard{};
        {
            std::scoped_lock lock(mutex_);
            if (!sameLoan(work) || phase_!=Phase::reviewing) return {};
            relay_->store(Access::denied);
            relay_.reset();
            if (cancelled_) {
                last_=Finish::discarded;
                phase_=Phase::retiring;
                discard=cookie_;
            } else if (!stillAuthorized(fresh)) discard=beginRetire(fresh);
            else if (!format || !format->valid() ||
                     (offer_->input.rate && offer_->input.rate!=format->rate) ||
                     (offer_->input.channels && offer_->input.channels!=format->channels)) {
                last_=Finish::unavailable;
                phase_=Phase::retiring;
                discard=cookie_;
            } else {
                approved=reviewed_=FormatReview{work.gesture,work.view,*format};
                phase_=Phase::reviewed;
            }
        }
        if (discard) retireReply(work.held.sameOffer.nonce,discard,cookies_->revoke(discard));
        return approved;
    }

    [[nodiscard]] std::optional<ReviewedStart> claimReviewedStart(Id id,ReviewAction press,
                                        Id reviewGesture,std::optional<unsigned> channel) {
        if (!reviewRequired_ || !validPress(press)) return {};
        const auto actor=threadOwner();
        std::optional<Offer> observed;
        {
            std::scoped_lock lock(mutex_);
            if (!canRecord(id,press,actor)) return {};
            observed=offer_;
        }
        const auto fresh=permission(*observed);
        std::optional<ReviewedStart> launch;
        Cookie discard{};
        {
            std::scoped_lock lock(mutex_);
            if (!canRecord(id,press,actor)) return {};
            if (!stillAuthorized(fresh)) discard=beginRetire(fresh);
            else if (reviewGesture!=reviewed_->gesture || press.view!=reviewed_->view) {
                last_=Finish::expired;
                phase_=Phase::retiring;
                discard=cookie_;
            } else if (!channel || *channel>=reviewed_->format.channels) {
                // A user may still choose a valid explicit channel with a
                // fresh button press. Never fill one from a device default.
                action_=press.gesture;
            } else {
                auto scope=std::make_shared<std::atomic<Access>>(Access::allowed);
                auto choice=offer_->input;
                choice.rate=reviewed_->format.rate;
                choice.channels=reviewed_->format.channels;
                choice.monoChannel=*channel;
                launch=ReviewedStart{Transfer{*offer_,cookie_,press.gesture},
                    ReviewLoan{Transfer{*offer_,cookie_,press.gesture},permissionRevision_,
                               press.gesture,press.view,scope},reviewed_->format};
                launchChoice_=choice;
                startLoan(press,actor,std::move(scope),Phase::taking);
            }
        }
        if (discard) retireReply(id,discard,cookies_->revoke(discard));
        return launch;
    }

    // No Start on permission completion. The owner calls this when a
    // *different* user Start action names the current capture receipt.
    [[nodiscard]] std::optional<Transfer> claimStart(Id id,bool explicitStart) {
        std::optional<Offer> observed;
        {
            std::scoped_lock lock(mutex_);
            if (reviewRequired_ || !explicitStart || !current(id) || phase_!=Phase::ready || cancelled_) return {};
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
        if (reviewRequired_ && (!taken.reviewGesture || taken.reviewGesture!=action_ ||
            !owner_ || owner_!=threadOwner() || !launchChoice_ || offer_->input!=taken.sameOffer.input ||
            offer_->target.pathForActivation()!=taken.sameOffer.target.pathForActivation()))
            return {};
        if (relay_) relay_->store(Access::denied); // end the temporary format-only loan
        relay_.reset();
        if (!retired) {
            phase_=Phase::quarantined;
            last_=Finish::uncertain;
            return {};
        }
        cookie_=0;
        if (cancelled_ || !resolved || !verifies(*offer_,latest) || latest.policyRevision!=permissionRevision_) {
            last_=cancelled_?Finish::discarded:!resolved?Finish::failed:Finish::expired;
            if (reviewRequired_) phase_=Phase::returning;
            else finishLocked();
            return {};
        }
        try {
            auto state=std::make_shared<std::atomic<Access>>(Access::allowed);
            auto result=Lease{*offer_,state};
            if (reviewRequired_) result.sameOffer.input=*launchChoice_;
            relay_=std::move(state);
            phase_=Phase::issued;
            last_=Finish::handedOff;
            return result;
        } catch (...) {
            last_=Finish::failed;
            if (reviewRequired_) phase_=Phase::returning;
            else finishLocked();
            return {};
        }
    }

    // Failure after retiring the global cookie may still hold a local COM
    // reference. The native owner must reset it before releasing this gate.
    [[nodiscard]] bool rejectedStartReturned(const Transfer& taken) {
        std::scoped_lock lock(mutex_);
        if (!reviewRequired_ || !current(taken.sameOffer.nonce) || phase_!=Phase::returning ||
            cookie_ || taken.reviewGesture!=action_ || !owner_ || owner_!=threadOwner()) return false;
        finishLocked();
        return true;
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
                case Phase::ready:
                case Phase::reviewed: last_=Finish::discarded; phase_=Phase::retiring; scrub=cookie_; break;
                default: break; // opening/reviewing/taking/issued must settle their owner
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

    using Actor=std::shared_ptr<const bool>;
    static const Actor& threadOwner() {
        // Keeping the token alive prevents recycling from masquerading as
        // the same owner even if the OS reuses the thread number.
        static thread_local const auto actor=std::make_shared<const bool>(true);
        return actor;
    }
    [[nodiscard]] static bool validPress(ReviewAction p) noexcept {return p.explicitPress && p.gesture && p.view;}
    [[nodiscard]] bool canReview(Id id,ReviewAction p,const Actor& actor) const noexcept {
        return current(id) && !cancelled_ && (!owner_ || owner_==actor) && p.gesture>action_ &&
               (phase_==Phase::ready || phase_==Phase::reviewed);
    }
    [[nodiscard]] bool canRecord(Id id,ReviewAction p,const Actor& actor) const noexcept {
        return current(id) && !cancelled_ && reviewed_ && owner_==actor &&
               p.gesture>action_ && phase_==Phase::reviewed;
    }
    [[nodiscard]] bool sameLoan(const ReviewLoan& l) const {
        return current(l.held.sameOffer.nonce) && cookie_ && l.held.exactCookie==cookie_ &&
               l.held.reviewGesture==action_ && l.gesture==action_ && l.policyRevision==permissionRevision_ &&
               l.view==view_ && owner_ && owner_==threadOwner() && relay_ && l.scopedPermission==relay_ &&
               l.held.sameOffer.input==offer_->input &&
               l.held.sameOffer.target.pathForActivation()==offer_->target.pathForActivation();
    }
    [[nodiscard]] bool stillAuthorized(const Evidence& e) const noexcept {
        return verifies(*offer_,e) && e.policyRevision==permissionRevision_;
    }
    Cookie beginRetire(const Evidence& e) noexcept {
        last_=e.access==Access::denied?Finish::denied:Finish::expired;
        phase_=Phase::retiring;
        return cookie_;
    }
    void startLoan(ReviewAction press,const Actor& actor,std::shared_ptr<std::atomic<Access>> state,Phase phase) noexcept {
        owner_=actor;
        action_=press.gesture;
        view_=press.view;
        relay_=std::move(state);
        phase_=phase;
    }
    [[nodiscard]] bool current(Id id) const noexcept {return id && offer_ && offer_->nonce==id;}
    void finishLocked() noexcept {
        offer_.reset(); relay_.reset(); cookie_=0; permissionRevision_=0; cancelled_=false; phase_=Phase::idle;
        owner_.reset(); reviewed_.reset(); launchChoice_.reset(); action_=view_=0;
    }
    void retireReply(Id id,Cookie c,bool retired) {
        std::scoped_lock lock(mutex_);
        if (!current(id) || phase_!=Phase::retiring || c!=cookie_) return;
        if (retired) finishLocked();
        else {phase_=Phase::quarantined; last_=Finish::uncertain;}
    }

    const std::shared_ptr<CookieOwner> cookies_;
    const std::shared_ptr<PermissionSource> privacy_;
    const bool enabled_,reviewRequired_;
    mutable std::mutex mutex_;
    Id nonce_{},permissionRevision_{},action_{},view_{};
    Cookie cookie_{};
    std::optional<Offer> offer_;
    std::optional<FormatReview> reviewed_;
    std::optional<raw::Choice> launchChoice_;
    Actor owner_;
    std::shared_ptr<std::atomic<Access>> relay_;
    bool cancelled_{};
    Phase phase_{Phase::idle};
    Finish last_{Finish::none};
};
}
