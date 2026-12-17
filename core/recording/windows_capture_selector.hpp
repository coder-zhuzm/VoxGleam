#pragma once
#include "core/recording/wasapi_mic_activation.hpp"
#include <algorithm>
#include <stop_token>

namespace voxgleam::recording::windows_capture_selector {
namespace act=mic_activation;
using Revision=act::Revision;
constexpr std::size_t maxCaptureInterfaces=1024;
constexpr std::size_t maxIdUnits=4096;

enum class Status { idle, refreshing, listed, denied, unsupported, timedOut, cancelled, failed, expired };
struct ObservedRow {
    std::wstring interfaceId,deviceName;
    bool enabled{},fromAudioCaptureSelector{};
};
struct Read {
    Status status{Status::failed};
    std::vector<ObservedRow> rows;
    std::uint32_t nativeCode{};
};
struct Item {
    Revision refreshed{};
    std::size_t slot{}; // 1-based, never reuse across revisions
    std::wstring display;
};

class Session;
class Refresh final {
    struct Scoped {
        std::atomic_bool active{true},readClaimed{false};
    };
public:
    [[nodiscard]] Revision revision() const noexcept {return revision_;}
    [[nodiscard]] bool active() const noexcept {return scope_ && scope_->active.load();}
    // Call from the explicit read port only. Revoked, copied and duplicate
    // tickets cannot issue a second read.
    [[nodiscard]] bool claim() const noexcept {
        if (!active()) return false;
        return !scope_->readClaimed.exchange(true) && active();
    }
private:
    friend class Session;
    explicit Refresh(Revision r,std::shared_ptr<Scoped> gate):scope_(std::move(gate)),revision_(r) {}
    std::shared_ptr<Scoped> scope_;
    Revision revision_{};
};

class Session final {
public:
    Session()=default;
    Session(const Session&)=delete;
    Session& operator=(const Session&)=delete;
    ~Session() {invalidate();}
    // Main/owner thread only. Part of the actual refresh verb, not creation,
    // view appearance, timer, topology notification or implicit retry.
    [[nodiscard]] std::optional<Refresh> begin(bool explicitRefresh) {
        if (!explicitRefresh) return {};
        invalidate();
        if (revision_==std::numeric_limits<Revision>::max()) {
            status_=Status::failed; return {};
        }
        pending_=std::make_shared<Refresh::Scoped>();
        status_=Status::refreshing;
        return Refresh(++revision_,pending_);
    }
    [[nodiscard]] bool accept(const Refresh& token,Read result) {
        if (token.revision_!=revision_ || token.scope_!=pending_ || !token.active() ||
            !pending_->readClaimed.load()) return false;
        pending_->active.store(false);
        pending_.reset();
        if (result.status!=Status::listed) {
            switch (result.status) {
                case Status::denied: case Status::unsupported: case Status::timedOut:
                case Status::cancelled: status_=result.status; break;
                default: status_=Status::failed; break;
            }
            return true;
        }
        if (result.rows.size()>maxCaptureInterfaces) {status_=Status::failed; return true;}
        try {
            std::vector<act::InterfaceRow> observed;
            observed.reserve(result.rows.size());
            for (const auto& r:result.rows) {
                if (r.interfaceId.empty() || r.interfaceId.size()>maxIdUnits) continue;
                observed.push_back({r.interfaceId,
                    r.enabled && r.fromAudioCaptureSelector?act::Source::exactActiveCaptureInterface:act::Source::unknown});
            }
            auto exact=std::make_unique<act::InterfaceDirectory>(observed);
            // InterfaceDirectory rejects duplicate strings even if one of the
            // conflicting rows is disabled; skip invalid rows without shifting
            // their friendly names onto another identity.
            std::vector<Item> shown;
            for (std::size_t slot=1;slot<=observed.size();++slot) {
                const auto target=exact->choose(slot);
                if (!target) continue;
                const auto path=target->pathForActivation();
                const auto same=std::find_if(result.rows.begin(),result.rows.end(),[&](const auto& r) {
                    return r.interfaceId==path;
                });
                if (same==result.rows.end()) {status_=Status::failed; return true;}
                shown.push_back({revision_,slot,cleanName(*same)+L"  ["+std::to_wstring(slot)+L"]"});
            }
            catalog_=std::move(exact);
            items_=std::move(shown);
            status_=Status::listed;
        } catch(...) { status_=Status::failed; }
        return true;
    }
    // Owner must forward departure/uncertain topology here. No watcher, no
    // automatic refresh and no carry-forward of an identical label or path.
    void invalidate() noexcept {
        if (pending_) pending_->active.store(false);
        pending_.reset();
        if (catalog_) catalog_->revoke();
        catalog_.reset();
        items_.clear();
        status_=Status::expired;
    }
    [[nodiscard]] Status status() const noexcept {return status_;}
    [[nodiscard]] std::span<const Item> items() const & noexcept {return items_;}
    std::span<const Item> items() const &&=delete;

    // Pass both values from the selected row, on the explicit pick. No
    // default selection (even a single row), label lookup or GetId mapping.
    [[nodiscard]] std::optional<act::Target> choose(Revision refreshed,std::size_t slot) const {
        if (!catalog_ || status_!=Status::listed || !slot || refreshed!=revision_) return {};
        if (std::none_of(items_.begin(),items_.end(),[&](const Item& v){return v.slot==slot;})) return {};
        return catalog_->choose(slot);
    }
private:
    static std::wstring cleanName(const ObservedRow& row) {
        std::wstring label;
        const auto same=row.deviceName==row.interfaceId || row.deviceName.find(row.interfaceId)!=std::wstring::npos;
        if (!same) for (const auto c:row.deviceName.substr(0,96)) {
            const auto u=static_cast<std::uint32_t>(c);
            if (u<32 || (u>=127 && u<=159) || (u>=0x200b && u<=0x200f) ||
                (u>=0x2028 && u<=0x202e) || (u>=0x2066 && u<=0x2069)) continue;
            label.push_back(c);
        }
        if (!label.empty() && label.back()>=0xd800 && label.back()<=0xdbff) label.pop_back();
        if (label.find_first_not_of(L' ')==std::wstring::npos) label=L"Microphone";
        return label;
    }

    Status status_{Status::idle};
    Revision revision_{};
    std::shared_ptr<Refresh::Scoped> pending_;
    std::unique_ptr<act::InterfaceDirectory> catalog_;
    std::vector<Item> items_;
};

#ifdef _WIN32
// Explicit refresh ticket required. Invoke on a dedicated MTA worker only;
// no package probing dialog, default device fallback or stream activation.
[[nodiscard]] Read readNativeAfterRefresh(const Refresh&,std::stop_token={}) noexcept;
#endif
}
