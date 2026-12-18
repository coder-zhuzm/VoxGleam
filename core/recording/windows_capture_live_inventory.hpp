#pragma once
#include "core/recording/windows_capture_selector.hpp"
#include <chrono>
#include <mutex>

namespace voxgleam::recording::windows_capture_live_inventory {
namespace sel=windows_capture_selector;
namespace mic=mic_activation;

enum class Phase { enumerating, ready, revoked };
enum class Action { none, explicitRefresh };
using Time=std::chrono::steady_clock::time_point;
using ReadClock=Time(*)() noexcept;

class WatchEpoch;
class Row final {
public:
    [[nodiscard]] std::wstring_view display() const & noexcept {return item_.display;}
    std::wstring_view display() const &&=delete;
private:
    friend class WatchEpoch;
    struct Identity {};
    Row(sel::Item item,std::shared_ptr<const Identity> identity)
        :item_(std::move(item)),identity_(std::move(identity)) {}
    sel::Item item_;
    std::shared_ptr<const Identity> identity_;
};

// One watcher epoch only. Event adapters feed the initial Added rows *from
// that watcher*, not a separate FindAllAsync catalog. Any change, disconnect,
// stop or uncertain notification after enumeration revokes the whole epoch;
// reappearance at the same path cannot resurrect a prior selection. This
// has no microphone/activation authority.
class WatchEpoch final {
public:
    explicit WatchEpoch(ReadClock now=&std::chrono::steady_clock::now)
        :now_(now?now:&std::chrono::steady_clock::now),started_(now_()),ticket_(catalog_.begin(true)) {
        if(!ticket_ || !ticket_->claim()) phase_=Phase::revoked;
    }
    WatchEpoch(const WatchEpoch&)=delete;
    WatchEpoch& operator=(const WatchEpoch&)=delete;

    // Called at Added event entry, before reading WinRT row properties.
    [[nodiscard]] bool acceptingInitialAddition() noexcept {
        const std::scoped_lock lock(mutex_);
        expireLocked();
        if(phase_==Phase::ready || pendingAdds_>=sel::maxCaptureInterfaces) revokeLocked();
        if(phase_!=Phase::enumerating) return false;
        ++pendingAdds_;
        return true;
    }
    void added(sel::ObservedRow row) noexcept {
        const std::scoped_lock lock(mutex_);
        expireLocked();
        if(phase_!=Phase::enumerating || !pendingAdds_ || rows_.size()>=sel::maxCaptureInterfaces ||
           !row.fromAudioCaptureSelector || row.interfaceId.empty() || row.interfaceId.size()>sel::maxIdUnits) {
            revokeLocked();
            return;
        }
        --pendingAdds_;
        try { rows_.push_back(std::move(row)); } catch(...) { revokeLocked(); }
    }
    void enumerationCompleted() noexcept {
        const std::scoped_lock lock(mutex_);
        expireLocked();
        // A synchronous property read can reenter an owner. An incomplete
        // Added payload must never yield a ready, partially observed epoch.
        if(phase_!=Phase::enumerating || !ticket_ || pendingAdds_) {revokeLocked(); return;}
        try {
            if (catalog_.accept(*ticket_,{sel::Status::listed,std::move(rows_),0}) &&
                catalog_.status()==sel::Status::listed) {
                phase_=Phase::ready;
                ticket_.reset();
                return;
            }
        } catch(...) {}
        revokeLocked();
    }
    // All Removed/Updated/Stopped, and any invalidated owner/monitor.
    void revoke() noexcept {
        const std::scoped_lock lock(mutex_);
        revokeLocked();
    }
    [[nodiscard]] Phase phase() noexcept {
        const std::scoped_lock lock(mutex_);
        expireLocked();
        return phase_;
    }
    [[nodiscard]] std::vector<Row> rows() const {
        const std::scoped_lock lock(mutex_);
        if(phase_!=Phase::ready) return {};
        std::vector<Row> view;
        for(const auto& item:catalog_.items()) view.push_back(Row(item,identity_));
        return view;
    }
    [[nodiscard]] std::optional<mic::Target> choose(const Row& row) const {
        const std::scoped_lock lock(mutex_);
        if(phase_!=Phase::ready || row.identity_!=identity_) return {};
        return catalog_.choose(row.item_.refreshed,row.item_.slot);
    }
private:
    void expireLocked() noexcept {
        if(phase_!=Phase::enumerating) return;
        const auto sample=now_();
        if(sample<started_ || sample-started_>=std::chrono::seconds(5)) revokeLocked();
    }
    void revokeLocked() noexcept {
        phase_=Phase::revoked;
        pendingAdds_=0;
        catalog_.invalidate(); // revokes shared liveness on all issued targets
        ticket_.reset();
        rows_.clear();
    }
    const ReadClock now_;
    const Time started_;
    mutable std::mutex mutex_;
    sel::Session catalog_;
    std::optional<sel::Refresh> ticket_;
    Phase phase_{Phase::enumerating};
    std::size_t pendingAdds_{};
    std::vector<sel::ObservedRow> rows_;
    const std::shared_ptr<const Row::Identity> identity_=std::make_shared<Row::Identity>();
};

#if defined(_WIN32) && defined(VOXGLEAM_COMPILE_WINDOWS_LIVE_CAPTURE_WATCH_FIXTURE)
// Opaque typed result of the real native watcher. Synthetic WatchEpoch types
// cannot produce one. It exposes no path, no handle and no permission token.
class NativeSelection final {
public:
    [[nodiscard]] bool live() const noexcept {return target_.active();}
private:
    friend class NativeWatch;
    explicit NativeSelection(mic::Target target) noexcept :target_(std::move(target)) {}
    mic::Target target_;
};

class NativeWatch final {
public:
    // Separate developer-only compile. Use on one initialized WinRT owner
    // on an explicit refresh; no default product caller, no activation.
    [[nodiscard]] static std::unique_ptr<NativeWatch> start(Action) noexcept;
    ~NativeWatch();
    NativeWatch(const NativeWatch&)=delete;
    NativeWatch& operator=(const NativeWatch&)=delete;
    [[nodiscard]] Phase phase() const noexcept; // owner polls; a revoked watcher will stop
    [[nodiscard]] std::vector<Row> rows() const;
    [[nodiscard]] std::optional<NativeSelection> choose(const Row&) const;
private:
    struct Impl;
    explicit NativeWatch(std::unique_ptr<Impl> watch) noexcept;
    std::unique_ptr<Impl> watch_;
};
#endif
}
