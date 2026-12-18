#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <thread>
#include <utility>

namespace voxgleam::recording::windows_mic_consent {
using Id=std::uint64_t;
using Time=std::chrono::steady_clock::time_point;
using ReadClock=Time(*)() noexcept;

// Generations supplied by the eventual UI owner, not OS identity receipts.
// Never serialize account names, native endpoint paths or capability objects.
struct Context {
    Id application{},user{},window{},view{},catalog{},incarnation{},policy{};
    [[nodiscard]] constexpr bool complete() const noexcept {
        return application && user && window && view && catalog && incarnation && policy;
    }
    friend bool operator==(const Context&,const Context&)=default;
};

enum class Access { unknown, allowed, denied, promptRequired, notDeclared };
enum class Launch { notStarted, pending, uncertain };
enum class Phase { idle, waiting, retiring, eligibleForRead };
struct Terminal { Access result{Access::unknown}; };

// Valid ONLY inside one owner-thread submit. Native port claims this at the
// last instant before RequestAccessAsync, after checking its real HWND/STA.
// A status check, timer, or callback cannot construct it.
class StartWindow final {
public:
    StartWindow(const StartWindow&)=delete;
    StartWindow& operator=(const StartWindow&)=delete;
    [[nodiscard]] bool claim() const noexcept {
        if (std::this_thread::get_id()!=thread_ || fence_!=expected_) return false;
        auto n=now_();
        if (n<issued_ || n-issued_>=age) return false;
        if (claimed_.exchange(true)) return false;
        n=now_();
        return fence_==expected_ && n>=issued_ && n-issued_<age;
    }
private:
    friend class Ledger;
    static constexpr auto age=std::chrono::milliseconds(750);
    StartWindow(Time issued,ReadClock now,std::thread::id thread,const Id& fence) noexcept
        :issued_(issued),now_(now),thread_(thread),fence_(fence),expected_(fence) {}
    Time issued_;
    ReadClock now_;
    std::thread::id thread_;
    const Id& fence_;
    const Id expected_;
    mutable std::atomic_bool claimed_{};
};

// A trusted port instance keeps the SAME capability object and monitor for
// start, terminal result and each subsequent check. Never infer Allowed
// from HRESULT, presence in the picker, a successful activation, or an
// access-change notification. No capture/stream authority in this interface.
class Port {
public:
    virtual ~Port()=default;
    // Only call from the explicit UI handler, not while arming/stopping.
    [[nodiscard]] virtual Launch start(const StartWindow&) noexcept=0;
    // Nonblocking. Empty means no positive proof of terminal retirement.
    [[nodiscard]] virtual std::optional<Terminal> poll() noexcept=0;
    // A monotonic loss latch (changed/disconnected/unregistered). No upgrade.
    // Must not call back into the UI or dispatch messages.
    [[nodiscard]] virtual bool monitorCurrent() const noexcept=0;
    // Fresh nonprompting read of the retained capability only.
    [[nodiscard]] virtual Access check() noexcept=0;
};

class Gesture final {
public:
    Gesture(const Gesture&)=default;
    Gesture& operator=(const Gesture&)=default;
private:
    friend class Ledger;
    struct Mark {};
    explicit Gesture(std::shared_ptr<const Mark> mark) noexcept :mark_(std::move(mark)) {}
    std::shared_ptr<const Mark> mark_;
};

// Deliberately distinct from the first RequestAccessAsync click. A receipt
// from this second gesture is just a local application-level observation,
// not a device lease, cookie, path, or authority to activate/record.
class LocalReviewGesture final {
public:
    LocalReviewGesture(const LocalReviewGesture&)=default;
    LocalReviewGesture& operator=(const LocalReviewGesture&)=default;
private:
    friend class Ledger;
    struct Mark {};
    explicit LocalReviewGesture(std::shared_ptr<const Mark> mark) noexcept:mark_(std::move(mark)) {}
    std::shared_ptr<const Mark> mark_;
};
enum class LocalReviewResult { stale, unavailable, appAllowedNow };
struct NativeLocalReviewAccess;
struct LocalReviewFixture;

// Developer-only policy owner. There is intentionally no PermissionSource
// or production recording binding. Same-thread calls against an explicit current view.
// UI must replace generations (including monitor/policy and visibility) on
// loss/device change/re-entry; after shutdown this ledger cannot re-arm.
class Ledger final {
public:
    explicit Ledger(ReadClock now=&std::chrono::steady_clock::now) noexcept
        :now_(now?now:&std::chrono::steady_clock::now),thread_(std::this_thread::get_id()) {}
    Ledger(const Ledger&)=delete;
    Ledger& operator=(const Ledger&)=delete;

    void enter(Context scope) noexcept {
        if (!owner() || stopped_) return;
        if (!scope.complete()) {leave();return;}
        if (context_==scope) return;
        invalidate();
        context_=scope;
    }
    void leave() noexcept {
        if (!owner()) return;
        context_.reset();
        invalidate();
    }
    void shutdown() noexcept {
        if (!owner()) return;
        stopped_=true;
        leave();
    }
    // Cancellation and timeout invalidate now, with no assumption that an
    // already issued OS prompt disappeared. Only poll may retire it.
    void cancel() noexcept {if (owner()) invalidate();}

    [[nodiscard]] std::optional<Gesture> explicitPress(Context scope,bool directUserAction) {
        if (!owner() || insidePort_ || !directUserAction || stopped_ || !context_ || *context_!=scope || pending_) return {};
        invalidate(); // a new explicit request drops any earlier observation
        if (stopped_ || !context_ || *context_!=scope) return {};
        gesture_=std::make_shared<Gesture::Mark>();
        pressedAt_=now_();
        return Gesture(gesture_);
    }
    [[nodiscard]] bool submit(const Gesture& click,Context scope,std::unique_ptr<Port> fresh) noexcept {
        if (!owner() || insidePort_ || stopped_ || pending_ || !context_ || *context_!=scope ||
            !gesture_ || click.mark_!=gesture_) return false;
        gesture_.reset(); // even failed/late native attempts cannot reuse the click
        if (!fresh || !young(pressedAt_,StartWindow::age)) return false;
        try {
            CallFrame frame(insidePort_);
            const auto fence=fence_;
            auto exact=std::shared_ptr<Port>(std::move(fresh));
            approved_.reset();
            port_.reset();
            if (fence_!=fence || stopped_ || !young(pressedAt_,StartWindow::age)) return false;
            StartWindow permit(pressedAt_,now_,thread_,fence_);
            const auto startedAt=now_();
            const auto outcome=exact->start(permit);
            if (outcome==Launch::notStarted) return false;
            const bool eligible=outcome==Launch::pending && permit.claimed_.load() && exact->monitorCurrent() &&
                fence_==fence && !stopped_ && context_==scope && young(startedAt,promptAge);
            port_=std::move(exact);
            pending_=Pending{scope,startedAt,eligible};
            return eligible;
        } catch (...) {return false;} // allocation failure has issued no request
    }
    [[nodiscard]] Phase phase() const noexcept {
        if (!owner() || insidePort_) return Phase::idle;
        if (pending_) return pending_->eligible && young(pending_->started,promptAge)
            && port_->monitorCurrent()?Phase::waiting:Phase::retiring;
        if (approved_ && young(*approved_,approvalAge) && port_->monitorCurrent())
            return Phase::eligibleForRead;
        return Phase::idle;
    }
    void tick() noexcept {
        if (!owner() || insidePort_) return;
        if (!pending_) {
            if (approved_ && (!young(*approved_,approvalAge) || !port_->monitorCurrent())) invalidate();
            return;
        }
        CallFrame frame(insidePort_);
        const auto live=port_;
        if (!young(pending_->started,promptAge) || !live->monitorCurrent()) pending_->eligible=false;
        const auto result=live->poll();
        if (!result) return;
        const bool keep=!stopped_ && context_==pending_->scope && pending_->eligible &&
            young(pending_->started,promptAge) && live->monitorCurrent() && result->result==Access::allowed;
        pending_.reset();
        if (keep) approved_=now_();
        else port_.reset();
    }

    // This one observation is NOT Evidence, not an endpoint lease, and not
    // reusable for a later call. The candidate does not drive recording.
    [[nodiscard]] bool observedAllowedNow(Context scope) noexcept {
        return observedAllowed(scope,[](const Port&,Context) noexcept {return true;});
    }

    // Internal input of a native diagnostic's distinct explicit review action.
    // It neither creates a new request nor extends its approval lifetime.
    [[nodiscard]] std::optional<LocalReviewGesture> explicitLocalReviewPress(Context scope,bool directUserAction) {
        if(!owner() || insidePort_ || !directUserAction || stopped_ || pending_ || context_!=scope ||
           !approved_ || !young(*approved_,approvalAge) || !port_->monitorCurrent()) return {};
        review_=std::make_shared<LocalReviewGesture::Mark>();
        reviewPressedAt_=now_();
        return LocalReviewGesture(review_);
    }
    void cancelLocalReview() noexcept {
        if(owner()) {review_.reset();activeReview_.reset();}
    }
private:
    friend struct NativeLocalReviewAccess;
    friend struct LocalReviewFixture;

    template<class Bound> [[nodiscard]] LocalReviewResult consumeLocalReview(const LocalReviewGesture& action,
                                                       Context scope,Bound&& bound) noexcept {
        if(!owner() || insidePort_ || !review_ || action.mark_!=review_) return LocalReviewResult::stale;
        auto consumed=std::move(review_); // no reuse, retain independently of UI object lifetime
        const auto pressed=reviewPressedAt_;
        if(context_!=scope || !young(pressed,StartWindow::age)) return LocalReviewResult::stale;
        activeReview_=consumed;
        const bool allowed=observedAllowed(scope,bound);
        const bool notCancelled=activeReview_==consumed;
        activeReview_.reset();
        if(!allowed) return LocalReviewResult::unavailable;
        return notCancelled && young(pressed,StartWindow::age)
            ?LocalReviewResult::appAllowedNow:LocalReviewResult::stale;
    }
    template<class Bound> [[nodiscard]] bool observedAllowed(Context scope,Bound&& exactOwner) noexcept {
        if(!owner() || insidePort_ || stopped_ || pending_ || context_!=scope || !approved_) return false;
        CallFrame frame(insidePort_);
        const auto live=port_;
        const auto unchanged=fence_;
        if(!young(*approved_,approvalAge) || !live->monitorCurrent()) {invalidate();return false;}
        if(!exactOwner(*live,scope) || fence_!=unchanged) return false;
        const auto status=live->check();
        if(fence_!=unchanged) return false; // e.g. the STA message hid this view
        if(status==Access::allowed && young(*approved_,approvalAge) && live->monitorCurrent() &&
           exactOwner(*live,scope) && fence_==unchanged) return true;
        if(fence_==unchanged) invalidate(); // never overwrite a different view's reentrant change
        return false;
    }
    struct Pending {Context scope;Time started;bool eligible;};
    struct CallFrame {
        explicit CallFrame(bool& flag) noexcept :target(flag),previous(std::exchange(flag,true)) {}
        ~CallFrame(){target=previous;}
        bool& target;
        const bool previous;
    };
    static constexpr auto promptAge=std::chrono::seconds(45);
    static constexpr auto approvalAge=std::chrono::seconds(30);
    [[nodiscard]] bool owner() const noexcept {return std::this_thread::get_id()==thread_;}
    template<class Duration> [[nodiscard]] bool young(Time origin,Duration age) const noexcept {
        const auto n=now_();
        return n>=origin && n-origin<age;
    }
    void invalidate() noexcept {
        CallFrame frame(insidePort_);
        if (fence_!=std::numeric_limits<Id>::max()) ++fence_;
        else stopped_=true;
        gesture_.reset();
        review_.reset();
        activeReview_.reset();
        approved_.reset();
        if (pending_) pending_->eligible=false;
        else port_.reset();
    }
    const ReadClock now_;
    const std::thread::id thread_;
    std::optional<Context> context_;
    std::shared_ptr<const Gesture::Mark> gesture_;
    Time pressedAt_{},reviewPressedAt_{};
    std::shared_ptr<const LocalReviewGesture::Mark> review_,activeReview_;
    std::shared_ptr<Port> port_;
    std::optional<Pending> pending_;
    std::optional<Time> approved_;
    Id fence_{1};
    bool stopped_{},insidePort_{};
};

#if defined(_WIN32) && defined(VOXGLEAM_COMPILE_WINDOWS_MIC_CONSENT_CANDIDATE)
// Private developer-only SDK target or explicitly opt-in host. Handle is its current
// top-level GUI window and may never come from another process or thread.
[[nodiscard]] std::unique_ptr<Port> developerPort(void* ownerHwnd);
#if defined(VOXGLEAM_COMPILE_WINDOWS_MIC_CONSENT_LOCAL_REVIEW_FIXTURE)
// Same native app/user/WASAPI-free observation only. A generic injected
// Port will be refused before the real state or Windows APIs are read.
[[nodiscard]] LocalReviewResult completeNativeLocalReview(Ledger&,const LocalReviewGesture&,Context) noexcept;
#if defined(VOXGLEAM_COMPILE_WINDOWS_CAPTURE_EXACT_DIAGNOSTIC)
// Nonprompting post-activation observation only; not an activation permit.
[[nodiscard]] bool recheckNativeExactDiagnostic(Ledger&,Context) noexcept;
// Nonprompting owner/expiry/latch comparison only, used after the fresh
// review at the final native dispatch boundary. No fresh OS status query.
[[nodiscard]] bool nativeExactDiagnosticMonitorCurrent(Ledger&,Context) noexcept;
#endif
#endif
#endif
}
