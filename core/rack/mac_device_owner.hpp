#pragma once
#include "core/rack/coreaudio_duplex.hpp"
#include <optional>
#include <utility>

namespace voxgleam::rack::core_audio {

// Model for the Mac device section of the workbench. The controller calls this
// on a serialized non-realtime owner and shows only View, not raw Core Audio
// identity. A null runtime is intentional until the native SDK gate passes.
enum class OwnerPhase {
    unavailable, idle, opening, readyMuted, monitorRequested, draining, blocked
};
enum class OwnerNotice {
    none, routeChanged, rejected, busy, disconnected, invalidBlock, invalidControls, backpressure
};
struct DeviceView {
    OwnerPhase phase{OwnerPhase::unavailable};
    OwnerNotice notice{OwnerNotice::none};
    std::size_t displayedDevice{}; // one-based nonpersistent catalog number
    unsigned rate{},frames{},physicalInput{}; // physicalInput is also one-based
    bool actualFormatVerified{},refreshing{},mayReviewConnection{},mayReviewMonitor{},mayStop{};
};

template<class Monitor>
class MacDeviceOwner final {
public:
    using Time=DuplexMonitor::Time;
    // Monitor must outlive this owner and only ever be used by one owner.
    // Never marshal raw Monitor or transport operations to UI or render code.
    explicit MacDeviceOwner(Monitor* runtime=nullptr) noexcept : runtime_(runtime) {}
    MacDeviceOwner(const MacDeviceOwner&)=delete;
    MacDeviceOwner& operator=(const MacDeviceOwner&)=delete;
    ~MacDeviceOwner() { if (runtime_ && active()) (void)runtime_->stop(); }

    [[nodiscard]] DeviceView view() const noexcept {
        const auto current=runtime_?runtime_->state():StreamState::idle;
        const bool ready=current==StreamState::live && !draining_;
        const bool locked=active() && !ready && current!=StreamState::opening;
        auto phase=!runtime_?OwnerPhase::unavailable:
            draining_ || locked?OwnerPhase::draining:
            ready && requested_?OwnerPhase::monitorRequested:ready?OwnerPhase::readyMuted:
            active()?OwnerPhase::opening:notice_!=OwnerNotice::none?OwnerPhase::blocked:current!=StreamState::idle?OwnerPhase::blocked:OwnerPhase::idle;
        return {phase,notice_,selection_ && !forgetAfterDrain_?selection_->ordinal:0,selection_?selection_->route.rate:0,
                selection_?selection_->route.frames:0,selection_?selection_->mono+1U:0U,
                ready,pendingRefresh_!=0,
                bool(runtime_) && current==StreamState::idle && !active() && !pendingRefresh_ && selection_.has_value(),
                ready && !requested_ && !pendingRefresh_,
                bool(runtime_) && active()};
    }

    // Every response must echo its owner-issued request id. A refresh never
    // opens anything and always invalidates outstanding UI confirmations.
    [[nodiscard]] Id beginRefresh() noexcept {
        clearReviews();
        pendingRefresh_=next();
        return pendingRefresh_;
    }
    [[nodiscard]] bool acceptCatalog(Id refresh,Catalog fresh) noexcept {
        if (!refresh || refresh!=pendingRefresh_) return false;
        pendingRefresh_=0;
        acceptedCatalog_=refresh;
        clearReviews();
        if (selection_ && revalidateExact(selection_->route,fresh)!=BindResult::ready) {
            notice_=OwnerNotice::routeChanged;
            if (active()) {
                // Hide stale route from further selection but keep it visible
                // as the device pending teardown, until the drain receipt.
                forgetAfterDrain_=true;
                disconnect();
            } else selection_.reset();
        } else if (selection_ && !forgetAfterDrain_) {
            // Catalog order is presentation only. Update it for the exact
            // existing selection, never use it to retarget a session.
            for (std::size_t i=0;i<fresh.duplex.size();++i)
                if (fresh.duplex[i]==selection_->route) selection_->ordinal=i+1;
        }
        catalog_=std::move(fresh);
        return true;
    }
    [[nodiscard]] std::size_t displayedDevices() const noexcept {
        return catalog_.summary.status==InventoryStatus::ok?catalog_.duplex.size():0;
    }
    // Safe presentation only; UID/object ID never leave this model.
    struct RouteRow { std::size_t ordinal{}; unsigned nominalRate{},nominalFrames{}; bool selectable{}; };
    [[nodiscard]] RouteRow routeRow(Id revision,std::size_t ordinal) const noexcept {
        if (!revision || revision!=catalogRevision() || !ordinal || ordinal>displayedDevices()) return {};
        const auto& row=catalog_.duplex[ordinal-1];
        return {ordinal,row.rate,row.frames,revalidateExact(row,catalog_)==BindResult::ready &&
            (row.rate==44100 || row.rate==48000) && (row.frames==128 || row.frames==256)};
    }
    // Ordinal is usable only against this precise accepted catalog instance.
    // Start a new owner refresh whenever this menu becomes stale.
    [[nodiscard]] Id catalogRevision() const noexcept { return pendingRefresh_?0:acceptedCatalog_; }
    [[nodiscard]] bool select(Id revision,std::size_t ordinal,unsigned physicalInput) {
        if (!revision || revision!=catalogRevision() || active() || !ordinal ||
            ordinal>displayedDevices() || !physicalInput || physicalInput>32) return false;
        const auto& fromScreen=catalog_.duplex[ordinal-1];
        if (!routeRow(revision,ordinal).selectable) return false;
        clearReviews();
        selection_=Selection{fromScreen,ordinal,physicalInput-1};
        requested_=false;
        notice_=OwnerNotice::none;
        return true;
    }

    // Only explicit UI actions create/consume these expiring challenges. A
    // confirmed connection is never itself permission to turn monitors on.
    [[nodiscard]] Id reviewConnection(Time now) noexcept {
        if (!view().mayReviewConnection) return 0;
        return issue(openReview_,now);
    }
    [[nodiscard]] bool confirmConnection(Id review,bool userAccepted,
                                         bool verifiedHardwareDirectOff,Time now) noexcept {
        if (!consume(openReview_,review,now) || !view().mayReviewConnection ||
            !userAccepted || !verifiedHardwareDirectOff) return false;
        monitorReview_={};
        notice_=OwnerNotice::none;
        requested_=false;
        const auto proposed=runtime_->connect(selection_->route,selection_->mono,true,
                                               Monitoring::reviewedSoftwareOnly,now);
        lease_=proposed;
        if (!lease_) {
            notice_=OwnerNotice::rejected;
            // A failure may have partially registered IO. Preserve the
            // lock when the platform has not positively acknowledged close.
            if (runtime_->state()!=StreamState::idle) {
                draining_=true;
                disconnect();
            }
        }
        return lease_!=0;
    }

    [[nodiscard]] Id reviewMonitor(Time now) noexcept {
        if (!view().mayReviewMonitor) return 0;
        return issue(monitorReview_,now);
    }
    [[nodiscard]] bool confirmMonitor(Id review,bool userAccepted,Time now) noexcept {
        if (!consume(monitorReview_,review,now) || !userAccepted || !view().mayReviewMonitor) return false;
        // UI commands can arrive before the next periodic service. Check the
        // exact route and callback watchdog again before publishing audible
        // controls; a stale live flag is not a fresh monitoring approval.
        service(now);
        if (!view().mayReviewMonitor) return false;
        CallbackControls controls;
        controls.mix.armed=true;
        if (!runtime_->publish(lease_,controls)) {
            notice_=OwnerNotice::rejected;
            disconnect();
            return false;
        }
        // Mailbox acceptance is NOT proof that the listener heard audio.
        requested_=true;
        return true;
    }

    void service(Time now) noexcept {
        if (!runtime_ || !active()) return;
        if (draining_) {
            disconnect(); // retry exact teardown, never re-open
            return;
        }
        const auto progress=runtime_->service(now);
        switch (progress) {
            case StreamState::idle:
                notice_=OwnerNotice::disconnected;
                disconnect();
                break;
            case StreamState::opening:
            case StreamState::live: break;
            default:
                note(progress);
                disconnect();
                break;
        }
    }
    // Stop button (or monitoring off) closes the exact device. This avoids
    // presenting an as-yet-unapplied mute from a mailbox as instantaneous.
    void disconnect() noexcept {
        clearReviews();
        requested_=false;
        if (!runtime_ || !active()) return;
        draining_=true;
        const auto result=runtime_->stop();
        if (notice_==OwnerNotice::none) note(result);
        if (runtime_->state()==StreamState::idle) {
            lease_=0;
            draining_=false;
            if (forgetAfterDrain_) selection_.reset();
            forgetAfterDrain_=false;
        }
    }

private:
    struct Selection { DuplexCandidate route; std::size_t ordinal{}; unsigned mono{}; };
    struct Review { Id ticket{}; Time at{}; };
    static constexpr auto reviewLifetime=std::chrono::seconds(30);
    Id next() noexcept {
        if (issued_==std::numeric_limits<Id>::max()) return 0;
        return ++issued_;
    }
    Id issue(Review& target,Time now) noexcept {
        target={next(),now};
        return target.ticket;
    }
    static bool consume(Review& target,Id response,Time now) noexcept {
        const auto review=std::exchange(target,{});
        return response && review.ticket==response && now>=review.at && now-review.at<reviewLifetime;
    }
    bool active() const noexcept { return lease_ || draining_; }
    void clearReviews() noexcept { openReview_={}; monitorReview_={}; }
    void note(StreamState phase) noexcept {
        switch (phase) {
            case StreamState::busy: notice_=OwnerNotice::busy; break;
            case StreamState::changed: notice_=OwnerNotice::routeChanged; break;
            case StreamState::disconnected: notice_=OwnerNotice::disconnected; break;
            case StreamState::badBlock: notice_=OwnerNotice::invalidBlock; break;
            case StreamState::badControls: notice_=OwnerNotice::invalidControls; break;
            case StreamState::controlOverflow: notice_=OwnerNotice::backpressure; break;
            default: break;
        }
    }

    Monitor* const runtime_{};
    Catalog catalog_{};
    std::optional<Selection> selection_;
    OwnerNotice notice_{OwnerNotice::none};
    Review openReview_{},monitorReview_{};
    Id issued_{},pendingRefresh_{},acceptedCatalog_{},lease_{};
    bool draining_{},forgetAfterDrain_{},requested_{};
};
}
