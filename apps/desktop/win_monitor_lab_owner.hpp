#pragma once
#ifdef _WIN32
#include "core/rack/wasapi_preflight.hpp"
#include "win_monitor_lab_backing.hpp"
#if defined(VOXGLEAM_ENABLE_WASAPI_MONITOR_LAB) && defined(VOXGLEAM_ENABLE_WASAPI_SILENT_PROBE) && \
    defined(VOXGLEAM_ENABLE_WASAPI_RENDER_SHADOW)
#define VOXGLEAM_WINDOWS_LAB_PAGE_HAS_NATIVE 1
#include "core/rack/wasapi_monitor_lab.hpp"
#endif
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace desktop::win_monitor_lab {
namespace wa=voxgleam::rack::wasapi;
using voxgleam::rack::InventoryStatus;
enum class Access { unknown, denied, granted };
using ReadAccess=Access(*)() noexcept; // trusted OS-only, read-only, never prompts
using Clock=std::chrono::steady_clock;
enum class Action { refresh, inspect, audition
#ifdef VOXGLEAM_WINDOWS_PAGE_HAS_BACKING
    , prepareBacking
#endif
};
enum class End { refreshed, noPair, inspected, needsRefresh, cancelled, denied, unavailable,
                 unexpected, noStreamAcquired, closedAndDrained, closeUnknown
#ifdef VOXGLEAM_WINDOWS_PAGE_HAS_BACKING
                 , backingPrepared, backingRejected
#endif
};
struct Selection {
    int capture{},playback{}; // presentation indices in the current catalog ONLY
    unsigned rate{},period{},channel{}; // channel is one-based in UI
    bool operator==(const Selection&) const = default;
};
#ifdef VOXGLEAM_WINDOWS_PAGE_HAS_BACKING
inline BackingKey backingKey(Selection s,std::uint64_t revision) noexcept {
    return {revision,s.capture,s.playback,s.rate,s.period,s.channel};
}
#endif
struct Confirmations {
    bool headphonesLow{}, allowCapture{}, softwareOnlyDirectOff{};
    [[nodiscard]] bool all() const noexcept { return headphonesLow && allowCapture && softwareOnlyDirectOff; }
};
struct Job {
    Action action{};
    Selection selected;
    Confirmations confirmations;
    std::uint64_t revision{};
    Clock::time_point reviewExpires{};
    std::stop_source cancel;
#ifdef VOXGLEAM_WINDOWS_PAGE_HAS_BACKING
    std::filesystem::path backingPath{};
    std::shared_ptr<const BackingOffer> backing{};
    bool expectsBacking{};
#endif
};
struct Row {
    int index{};
    wa::Flow flow{};
    std::wstring label; // never include native IDs
    bool sessionOnly{};
};
struct Message {
    Action action{};
    End end{End::unexpected};
    std::uint64_t revision{};
    std::vector<Row> rows;
    wa::Inspection inspection;
    std::uint32_t nativeCode{},closeCode{};
    std::uint64_t submitted{},qualifying{};
    double relativePpm{};
    unsigned peakBuffered{},underruns{},overruns{};
    bool auditionCancelled{};
#ifdef VOXGLEAM_WINDOWS_PAGE_HAS_BACKING
    std::shared_ptr<const BackingOffer> backing;
#endif
#ifdef VOXGLEAM_WINDOWS_LAB_PAGE_HAS_NATIVE
    wa::ProbeEnd probeEnd{wa::ProbeEnd::notAuthorized};
#endif
};

// Persistent non-UI owner. No I/O until the page sends a command.
// The dedicated stop worker may wait for an in-flight ReleaseBuffer without
// blocking GUI actions. Stop acknowledgement isn't a native drain receipt.
class Owner final {
public:
    explicit Owner(ReadAccess read=nullptr):access_(read),
        worker_([this](std::stop_token s){work(s);})
#ifdef VOXGLEAM_WINDOWS_LAB_PAGE_HAS_NATIVE
        , stopWorker_([this](std::stop_token s){runStops(s);})
#endif
    {}
    Owner(const Owner&)=delete;
    Owner& operator=(const Owner&)=delete;
    ~Owner() {
        // Host must already have requested leave and observed mayLeave().
        // Defensive shutdown keeps control worker alive while native owner
        // drains; never detach workers that still borrow this object's state.
        cancel();
        worker_.request_stop(); wake_.notify_all();
        if(worker_.joinable()) worker_.join();
#ifdef VOXGLEAM_WINDOWS_LAB_PAGE_HAS_NATIVE
        stopWorker_.request_stop(); wake_.notify_all();
        if(stopWorker_.joinable()) stopWorker_.join();
#endif
    }
    [[nodiscard]] bool nativeAvailable() const noexcept {
#ifdef VOXGLEAM_WINDOWS_LAB_PAGE_HAS_NATIVE
        return access_!=nullptr;
#else
        return false;
#endif
    }

    [[nodiscard]] bool post(Job job) {
        const std::lock_guard lock(mutex_);
        if(occupied_ || clearPending_ || sealed_ || stopOutstanding_) return false;
        cancel_=job.cancel;
        task_=std::move(job);
        occupied_=true;
        wake_.notify_all();
        return true;
    }

    void cancel() noexcept {
        const std::lock_guard lock(mutex_);
        if(cancel_) cancel_->request_stop();
#ifdef VOXGLEAM_WINDOWS_LAB_PAGE_HAS_NATIVE
        if(active_ && !stopOutstanding_) {
            stopWork_=active_;
            stopOutstanding_=true;
        }
#endif
        wake_.notify_all();
    }

    [[nodiscard]] std::optional<Message> take() {
        const std::lock_guard lock(mutex_);
        if(stopOutstanding_ || !message_) return {};
        occupied_=false;
        return std::exchange(message_,std::nullopt);
    }

    // Clears worker-held exact endpoint choices/scope before losing the page.
    // requestClear may wait behind a read-only command or confirmed native close.
    // A failed/unknown close stays sealed and MUST NOT be treated as idle.
    void requestClear() noexcept {
        cancel();
        const std::lock_guard lock(mutex_);
        clearPending_=true;
        wake_.notify_all();
    }
    [[nodiscard]] bool mayLeave() const noexcept {
        const std::lock_guard lock(mutex_);
        return !occupied_ && !stopOutstanding_ && !clearPending_ && !sealed_;
    }

private:
    struct PreviewTicket {
        wa::PairChoice exact;
        Selection selection;
        std::uint64_t revision{};
        wa::Inspection inspection;
    };
    static std::optional<wa::PairChoice> choose(const wa::EndpointCatalog& catalog,Selection s) {
        const auto rows=catalog.choices();
        if(s.capture<=0 || s.playback<=0 || static_cast<std::size_t>(s.capture)>rows.size() ||
            static_cast<std::size_t>(s.playback)>rows.size()) return {};
        return catalog.choose(rows[static_cast<std::size_t>(s.capture)-1],
                              rows[static_cast<std::size_t>(s.playback)-1]);
    }
    static wa::InspectRequest inspectReq(Selection s) noexcept {
        return {wa::InspectConsent::inspectSelectedPair,s.rate,s.period,
                s.channel?s.channel-1:32};
    }
    static bool bothMatch(const wa::Inspection& x,const wa::Inspection& y) noexcept {
        return x.status==wa::InspectStatus::clockUnverified && y.status==x.status &&
            x.pair && y.pair && x.pair->capture==y.pair->capture && x.pair->playback==y.pair->playback;
    }
    void wipe() {
        ticket_.reset();
        catalog_={};
        if(scope_) scope_->revoke();
        scope_.reset();
    }

    [[nodiscard]] Message handle(const Job& job) {
        Message m;
        m.action=job.action; m.revision=job.revision;
        const auto stopped=job.cancel.get_token();
        if(stopped.stop_requested()) {m.end=End::cancelled;return m;}
        if(job.action==Action::refresh) {
            wipe();
            auto freshScope=std::make_unique<wa::CatalogSession>();
            auto found=wa::readEndpointCatalog(freshScope->lease(),stopped);
            if(stopped.stop_requested() || found.inventory.status==InventoryStatus::cancelled) {
                m.end=End::cancelled; return m;
            }
            if(found.inventory.status!=InventoryStatus::ok) {
                m.end=End::unavailable; m.nativeCode=found.inventory.errorCode; return m;
            }
            const auto choices=found.catalog.choices();
            for(std::size_t i=0;i<choices.size();++i)
                m.rows.push_back({static_cast<int>(i+1),choices[i].flow(),choices[i].label(),
                                  choices[i].sessionOnlyIdentity()});
            m.end=found.catalog.counts().selectablePairs?End::refreshed:End::noPair;
            scope_=std::move(freshScope);
            catalog_=std::move(found.catalog);
            return m;
        }
        if(!scope_) {m.end=End::needsRefresh;return m;}
        if(job.action==Action::inspect) {
            ticket_.reset();
            const auto exact=choose(catalog_,job.selected);
            if(!exact) {m.end=End::noPair;return m;}
            m.inspection=wa::inspectSharedPair(*exact,inspectReq(job.selected),scope_->lease(),stopped);
            m.end=stopped.stop_requested()?End::cancelled:End::inspected;
            if(m.end==End::inspected && bothMatch(m.inspection,m.inspection))
                ticket_.emplace(PreviewTicket{*exact,job.selected,job.revision,m.inspection});
            return m;
        }

#ifdef VOXGLEAM_WINDOWS_PAGE_HAS_BACKING
        if(job.action==Action::prepareBacking) {
            if(!ticket_ || ticket_->revision!=job.revision || ticket_->selection!=job.selected ||
               job.backingPath.empty() || !bothMatch(ticket_->inspection,ticket_->inspection)) {
                m.end=End::backingRejected; return m;
            }
            try {
                m.backing=prepareBackingOffer(job.backingPath,backingKey(job.selected,job.revision),stopped);
            } catch(const voxgleam::app::detail::Cancelled&) {
                m.end=End::cancelled; return m;
            } catch(...) {
                m.end=End::backingRejected; return m;
            }
            m.end=stopped.stop_requested()?End::cancelled:m.backing?End::backingPrepared:End::backingRejected;
            return m;
        }
#endif

#ifdef VOXGLEAM_WINDOWS_LAB_PAGE_HAS_NATIVE
        // Consume before doing any work. No retry/restore may reuse approval.
        auto reviewed=std::exchange(ticket_,std::nullopt);
        if(!reviewed || reviewed->revision!=job.revision || reviewed->selection!=job.selected ||
            !job.confirmations.all() || Clock::now()>=job.reviewExpires) {
            m.end=End::needsRefresh; return m;
        }
        if(!access_ || access_()!=Access::granted) {m.end=End::denied;return m;}
        // Re-read exactly the reviewed pair to catch changed shape/period.
        const auto current=wa::inspectSharedPair(reviewed->exact,inspectReq(job.selected),scope_->lease(),stopped);
        m.inspection=current;
        if(stopped.stop_requested()) {m.end=End::cancelled;return m;}
        if(!bothMatch(current,reviewed->inspection)) {m.end=End::needsRefresh;return m;}
        const auto verified=wa::revalidateSelection(reviewed->exact,scope_->lease(),stopped);
        auto lab=std::make_shared<wa::MonitorLab>();
        const auto scan=lab->candidates();
        // The same positions are only hints for crossing the two catalogs.
        // If numbering/group/identity changed there is no fallback by label,
        // ordinal, USB group, system default, or a different endpoint.
        const auto proposed=choose(scan.catalog,job.selected);
        const auto native=proposed?scan.catalog.validateMetadataOnly(*proposed):std::nullopt;
        if(stopped.stop_requested()) {m.end=End::cancelled;return m;}
        if(!verified || !native || verified->captureIdForNativeBinding().empty() ||
           verified->playbackIdForNativeBinding().empty() ||
           verified->captureIdForNativeBinding()!=native->captureIdForNativeBinding() ||
           verified->playbackIdForNativeBinding()!=native->playbackIdForNativeBinding() ||
           Clock::now()>=job.reviewExpires) {m.end=End::needsRefresh;return m;}
#ifdef VOXGLEAM_WINDOWS_PAGE_HAS_BACKING
        if(job.expectsBacking!=static_cast<bool>(job.backing) ||
           (job.backing && !stillCurrent(*job.backing,backingKey(job.selected,job.revision),stopped))) {
            m.end=stopped.stop_requested()?End::cancelled:End::backingRejected;
            return m;
        }
#endif
        if(access_()!=Access::granted) {m.end=End::denied;return m;}
        {
            const std::lock_guard lock(mutex_);
            if(stopped.stop_requested() || Clock::now()>=job.reviewExpires) {
                m.end=End::cancelled; return m;
            }
            active_=lab; // visible to the stop worker before any stream attempt
        }
        // Do not enter even the bounded native acquisition if there was a
        // late cancellation/expiry after the owner was made stoppable.
        if(stopped.stop_requested() || Clock::now()>=job.reviewExpires) {
            const std::lock_guard lock(mutex_);
            active_.reset();
            m.end=End::cancelled;
            return m;
        }
        unsigned duration=6000;
#ifdef VOXGLEAM_WINDOWS_PAGE_HAS_BACKING
        if(job.backing) duration=10000; // still within the native lab's hard cap
#endif
        const wa::LabRequest request{wa::LabConsent::currentHeadphonesCaptureAndSoftwareMonitor,
            true,true,job.selected.rate,job.selected.period,job.selected.channel-1,duration};
#ifdef VOXGLEAM_WINDOWS_PAGE_HAS_BACKING
        const auto ret=job.backing?lab->run(*proposed,request,job.backing->lane):lab->run(*proposed,request);
#else
        const auto ret=lab->run(*proposed,request);
#endif
        {
            const std::lock_guard lock(mutex_);
            active_.reset(); // stop worker's local shared_ptr remains valid
        }
        m.end=ret.stopConfirmed()?End::closedAndDrained:
              ret.native.close==wa::ProbeClose::noStreamAcquired?End::noStreamAcquired:End::closeUnknown;
        // A previously quarantined native process is not a clean no-open.
        if(ret.native.end==wa::ProbeEnd::closeUnconfirmed) m.end=End::closeUnknown;
        m.probeEnd=ret.native.end; m.nativeCode=ret.native.failureCode; m.closeCode=ret.native.closeCode;
        if(ret.native.inspection!=wa::InspectStatus::notRequested) m.inspection.status=ret.native.inspection;
        m.submitted=ret.nonSilentFramesSubmitted; m.qualifying=ret.witness.shadowBlocks;
        m.relativePpm=ret.witness.observedRelativePpm; m.peakBuffered=ret.witness.fifo.peakBuffered;
        m.underruns=ret.witness.fifo.underruns; m.overruns=ret.witness.fifo.overruns;
        m.auditionCancelled=ret.native.end==wa::ProbeEnd::cancelled || stopped.stop_requested();
#else
        m.end=End::unavailable;
#endif
        return m;
    }

    void work(std::stop_token stop) {
        for(;;) {
            std::optional<Job> running;
            {
                std::unique_lock lock(mutex_);
                wake_.wait(lock,stop,[this]{return task_.has_value() || clearPending_;});
                if(stop.stop_requested() && !task_) break;
                if(!task_) {wipe();clearPending_=false;continue;}
                running=std::exchange(task_,std::nullopt);
            }
            Message ret;
            try { ret=handle(*running); }
            catch(...) {
                ret.action=running->action; ret.revision=running->revision; ret.end=End::unexpected;
                // Once native code is entered, its run() is noexcept and returns
                // the receipt. If this invariant changes, fail closed.
#ifdef VOXGLEAM_WINDOWS_LAB_PAGE_HAS_NATIVE
                const std::lock_guard lock(mutex_);
                if(active_) ret.end=End::closeUnknown;
#endif
            }
            {
                const std::lock_guard lock(mutex_);
                if(ret.end==End::closeUnknown) sealed_=true;
                if(clearPending_) {wipe();clearPending_=false;}
                message_.emplace(std::move(ret));
                cancel_.reset();
            }
        }
        wipe();
    }
#ifdef VOXGLEAM_WINDOWS_LAB_PAGE_HAS_NATIVE
    void runStops(std::stop_token stop) {
        for(;;) {
            std::shared_ptr<wa::MonitorLab> job;
            {
                std::unique_lock lock(mutex_);
                wake_.wait(lock,stop,[this]{return static_cast<bool>(stopWork_);});
                if(!stopWork_) break;
                job=std::exchange(stopWork_,std::shared_ptr<wa::MonitorLab>{});
            }
            job->requestStop();
            {
                const std::lock_guard lock(mutex_);
                stopOutstanding_=false;
            }
        }
    }
#endif

    const ReadAccess access_{};
    mutable std::mutex mutex_;
    std::condition_variable_any wake_;
    std::optional<Job> task_;
    std::optional<Message> message_;
    std::optional<std::stop_source> cancel_{};
    bool occupied_{},stopOutstanding_{},clearPending_{},sealed_{};
    std::unique_ptr<wa::CatalogSession> scope_;
    wa::EndpointCatalog catalog_;
    std::optional<PreviewTicket> ticket_;
#ifdef VOXGLEAM_WINDOWS_LAB_PAGE_HAS_NATIVE
    std::shared_ptr<wa::MonitorLab> active_,stopWork_;
#endif
    std::jthread worker_;
#ifdef VOXGLEAM_WINDOWS_LAB_PAGE_HAS_NATIVE
    std::jthread stopWorker_;
#endif
};
} // namespace desktop::win_monitor_lab
#endif
