// SPDX-License-Identifier: MIT
// Explicit project owner for the separate opt-in linked pair recorder.
#pragma once
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
#include "apps/desktop/timeline_project_bootstrap.hpp"
#include "core/recording/mac_linked_catalog_handoff.hpp"
#include <atomic>
#include <set>

namespace voxgleam::desktop::mac_capture_project_selection {
namespace boot=timeline_project_bootstrap;
namespace link=recording::mac_linked_catalog;
using Id=recording::raw_input::Id;
enum class Phase { away, empty, loading, review, selected };
struct Ticket {
    Id visit{},ordinal{};
    friend bool operator==(const Ticket&,const Ticket&)=default;
};

class Owner final {
    class Permit final : public link::ProjectAuthority {
    public:
        explicit Permit(Id intent):intent_(intent){}
        [[nodiscard]] bool current(Id exact) const noexcept override {return exact==intent_ && !revoked_.load();}
        void retire() noexcept { revoked_.store(true); }
    private:
        const Id intent_;
        std::atomic<bool> revoked_{};
    };
public:
    Owner()=default;
    Owner(const Owner&)=delete;
    Owner& operator=(const Owner&)=delete;
    ~Owner(){leave();}
    [[nodiscard]] Phase phase() const noexcept {return phase_;}
    [[nodiscard]] bool ready() const noexcept {return phase_==Phase::selected && project_.has_value();}
    [[nodiscard]] bool enter() noexcept {
        if(phase_!=Phase::away || visit_==max)return false;
        ++visit_;phase_=Phase::empty;return true;
    }
    void leave() noexcept {
        revokePermit();
        requested_.reset();project_.reset();phase_=Phase::away;
    }
    // The existing bridge has finished its exact serialized close/abort
    // decision (and any enrollment). Keep the chosen project, not its take.
    void settled() noexcept {revokePermit();}
    void discard() noexcept {
        if(phase_==Phase::away)return;
        revokePermit();
        requested_.reset();project_.reset();phase_=Phase::empty;
    }
    [[nodiscard]] std::optional<Ticket> begin(bool explicitlyPressed) noexcept {
        if(!explicitlyPressed || phase_!=Phase::empty || ordinal_==max)return {};
        requested_=Ticket{visit_,++ordinal_};phase_=Phase::loading;return requested_;
    }
    [[nodiscard]] std::optional<Ticket> pending() const noexcept {return requested_;}
    [[nodiscard]] const boot::r::Key* shownId() const noexcept {
        return (phase_==Phase::review || ready()) && project_? &project_->key:nullptr;
    }
    [[nodiscard]] bool reviewed(Ticket task,std::optional<boot::Project> existing) noexcept {
        if(phase_!=Phase::loading || task!=requested_)return false;
        if(!existing || !existing->catalog || !boot::r::detail::nonzero(existing->key)) {discard();return false;}
        project_=std::move(*existing);phase_=Phase::review;return true;
    }
    [[nodiscard]] bool approve(Ticket shown,bool explicitlyPressed) noexcept {
        if(!explicitlyPressed || phase_!=Phase::review || shown!=requested_ || !project_)return false;
        phase_=Phase::selected;return true;
    }

    // The Workspace calls this only from the current Native backend's Record
    // intent, on its serialized message-thread owner, after an exact
    // destination descriptor is independently verified. No OS/device methods
    // are invoked here, and a receipt or old project cannot call this port.
    template<class NewKey>
    [[nodiscard]] std::optional<link::Context> issue(Id intent,const boot::r::Key& volume,NewKey&& generate) noexcept try {
        if(!ready() || !intent || intent<=greatest_)return {};
        greatest_=intent;
        revokePermit();
        if(!boot::r::detail::nonzero(volume) || used_.size()>=maxIssued)return {};
        const std::optional<boot::r::Key> fresh=std::invoke(generate);
        if(!fresh || !boot::r::detail::nonzero(*fresh) || !used_.insert(*fresh).second)return {};
        active_=std::make_shared<Permit>(intent);
        // Immutable take IDs start at version 1; same-app restart uses
        // OS entropy, and the native catalog is insert-only on collision.
        return link::Context{intent,project_->key,*fresh,volume,1,project_->catalog,active_};
    } catch(...) {return {};}

private:
    void revokePermit() noexcept {
        if(active_)active_->retire();
        active_.reset();
    }
    static constexpr auto max=std::numeric_limits<Id>::max();
    static constexpr std::size_t maxIssued=65536;
    Phase phase_{Phase::away};
    Id visit_{},ordinal_{},greatest_{};
    std::optional<Ticket> requested_;
    std::optional<boot::Project> project_;
    std::shared_ptr<Permit> active_;
    std::set<boot::r::Key> used_;
};
} // namespace voxgleam::desktop::mac_capture_project_selection
#endif
