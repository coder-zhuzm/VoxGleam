#pragma once
#include <atomic>
#include <cstdint>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace voxgleam::recording::mic_activation {
using Revision=std::uint64_t;

// The platform port must attest that a row came from the OS audio-capture
// DeviceInformation selector. This is NOT the Win32 MMDevice ID, friendly
// name, system-default token, or a product-specific synthesized path.
enum class Source { unknown, exactActiveCaptureInterface };
struct InterfaceRow {
    std::wstring id;
    Source source{};
};

class InterfaceDirectory;
class Target {
public:
    [[nodiscard]] bool active() const noexcept { return alive_ && alive_->load(std::memory_order_acquire); }
    [[nodiscard]] std::wstring_view pathForActivation() const & noexcept {
        return active()?std::wstring_view(id_):std::wstring_view{};
    }
    std::wstring_view pathForActivation() const &&=delete;
private:
    friend class InterfaceDirectory;
    Target(std::wstring id,std::shared_ptr<const std::atomic_bool> life)
        :id_(std::move(id)),alive_(std::move(life)) {}
    std::wstring id_;
    std::shared_ptr<const std::atomic_bool> alive_;
};

class InterfaceDirectory final {
public:
    explicit InterfaceDirectory(std::span<const InterfaceRow> rows) {
        if (rows.size()>1024) return;
        for (const auto& r:rows) {
            if (r.source!=Source::exactActiveCaptureInterface || r.id.empty() || r.id.size()>4096 ||
                r.id.find(L'\0')!=std::wstring::npos ||
                r.id.find_first_of(L"\r\n")!=std::wstring::npos || r.id.front()==L'{' || virtualPath(r.id))
                continue; // no default/device-interface class GUID tokens
            std::size_t matches=0;
            for (const auto& test:rows) if (test.id==r.id) ++matches;
            if (matches==1) targets_.push_back(Target(r.id,alive_));
        }
    }
    InterfaceDirectory(const InterfaceDirectory&)=delete;
    InterfaceDirectory& operator=(const InterfaceDirectory&)=delete;
    ~InterfaceDirectory() { revoke(); }
    void revoke() noexcept { alive_->store(false,std::memory_order_release); }
    [[nodiscard]] std::optional<Target> choose(std::size_t oneBased) const {
        if (!oneBased || oneBased>targets_.size() || !targets_[oneBased-1].active()) return {};
        return targets_[oneBased-1]; // explicit row, current scoped snapshot only
    }
private:
    static bool virtualPath(std::wstring_view s) noexcept {
        // Reject the virtual-process device namespace rather than infer
        // anything about a real DeviceInformation ID's contents.
        return s.size()>=4 && (s[0]==L'V' || s[0]==L'v') && (s[1]==L'A' || s[1]==L'a') &&
               (s[2]==L'D' || s[2]==L'd') && s[3]==L'\\';
    }
    std::shared_ptr<std::atomic_bool> alive_=std::make_shared<std::atomic_bool>(true);
    std::vector<Target> targets_;
};

enum class Completion { interfaceReturned, denied, systemCancelled, wrongThread, failure, revoked };
struct Receipt { Revision request{}; Completion result{Completion::failure}; std::uint32_t code{}; };
// A Receipt is the result of this activation attempt, NOT a general
// permission reading, a live microphone, or a D6 close/drain receipt.
class Gate final {
public:
    explicit Gate(bool optInCandidate=false) noexcept :enabled_(optInCandidate) {}
    // Application's explicit onClick only; never scheduled from startup,
    // settings inspection, reconnect, device selection or a retry loop.
    [[nodiscard]] Revision begin(const Target& selected,bool explicitRecordClick) {
        std::scoped_lock lock(mutex_);
        if (!enabled_ || !explicitRecordClick || !selected.active() || target_ ||
            next_==std::numeric_limits<Revision>::max()) return 0;
        target_=selected;
        return ++next_;
    }
    // The UI owner serializes begin/cancel and native submission; OS
    // completion may arrive on a different thread. Claim exactly once.
    [[nodiscard]] std::optional<Target> claim(Revision id) {
        std::scoped_lock lock(mutex_);
        if (!current(id) || claimed_ || result_ || cancelled_ || !target_->active()) return {};
        auto chosen=target_; // copy may allocate; do not consume claim on failure
        claimed_=true;
        return chosen;
    }
    void cancel(Revision id) {
        std::scoped_lock lock(mutex_);
        if (!current(id)) return;
        if (!claimed_ || result_) {clear(); return;}
        cancelled_=true; // OS prompt cannot be assumed dismissed; keep exclusivity.
    }
    void complete(Revision id,Completion status,std::uint32_t code=0) {
        std::scoped_lock lock(mutex_);
        if (!current(id) || !claimed_ || result_) return;
        if (cancelled_ || !target_->active()) {clear(); return;}
        result_=Receipt{id,status,code};
    }
    [[nodiscard]] std::optional<Receipt> take(Revision id) {
        std::scoped_lock lock(mutex_);
        if (!current(id) || !result_) return {};
        auto out=result_;
        if (!target_->active()) out=Receipt{id,Completion::revoked,0};
        clear(); // one delivery, even for decline
        return out;
    }
    [[nodiscard]] bool occupied() const {
        std::scoped_lock lock(mutex_);
        return target_.has_value();
    }
private:
    [[nodiscard]] bool current(Revision id) const noexcept {return id && id==next_ && target_.has_value();}
    void clear() noexcept {target_.reset(); result_.reset(); claimed_=cancelled_=false;}
    const bool enabled_;
    mutable std::mutex mutex_; // no audio thread, only UI and OS completion handlers
    Revision next_{};
    std::optional<Target> target_;
    std::optional<Receipt> result_;
    bool claimed_{},cancelled_{};
};

#if defined(_WIN32) && defined(VOXGLEAM_ENABLE_WINDOWS_EXPLICIT_MIC_ACTIVATION) && VOXGLEAM_ENABLE_WINDOWS_EXPLICIT_MIC_ACTIVATION
// Call immediately from the foreground application's STA UI click. A true
// return means a system request started, not permission granted. Does not
// initialize, start or read audio. No call site is installed in the app.
[[nodiscard]] bool requestOnForegroundSta(std::shared_ptr<Gate> gate,Revision id) noexcept;
#endif
}
