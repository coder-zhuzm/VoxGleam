// SPDX-License-Identifier: MIT
// Existing global process-slot capability for the unmounted Timeline route.
#pragma once
#include "apps/desktop/timeline_mac_output_boundary.hpp"

namespace voxgleam::desktop::timeline_mac_output_slot {
namespace native=timeline_mac_output_boundary;
using native::Cookie;
using native::Selected;
class Bridge;
class Permit;

// The actual graph owner supplies a pure, fresh check of the explicit output
// choice and exact pending stereo route cookie. Never manufacture this from
// an idle meter/a device row or repeat the request as if it were a live proof.
using Current=std::function<bool(const Selected&,const Cookie&)>;
namespace detail {
struct Scope final {
    Scope(native::route::Graph g,Current isCurrent):graph(std::move(g)),current(std::move(isCurrent)) {}
    const native::route::Graph graph;
    const Current current;
    std::stop_source visit;
    // UI/worker projection of the exact retained permit; does not keep the
    // slot alive after the Unit has positively drained. Serialized owner only.
    std::weak_ptr<Permit> held;
    [[nodiscard]] bool matches(const Selected& s,const Cookie& cookie) const noexcept try {
        return cookie && !visit.stop_requested() && graph.alive() && s.authority==graph &&
               s.output.approved(s.endpoint.rate) && s.output.endpoint==s.endpoint.object &&
               s.endpoint.output.channels==2 && !s.endpoint.uid.empty() &&
               (s.endpoint.rate==44100 || s.endpoint.rate==48000) && current && current(s,cookie) &&
               !visit.stop_requested() && graph.alive() && s.output.approved(s.endpoint.rate);
    } catch(...) {return false;}
};
}

class Permit final:public native::ProcessPermit {
public:
    Permit(const Permit&)=delete;
    Permit& operator=(const Permit&)=delete;
    ~Permit() override {
        revoke(); // callback permissions first; exact slot release only once
        if(key_)Slot::releaseTimeline(key_);
    }
    [[nodiscard]] bool current(const Selected& exact,const Cookie& cookie) const noexcept override {
        return matches(exact,cookie) && !live_.stop_requested() && Slot::currentTimeline(key_) &&
               scope_->matches(exact,cookie) && !live_.stop_requested() && Slot::currentTimeline(key_);
    }
    [[nodiscard]] std::stop_token lifetime() const noexcept override {return live_.get_token();}
private:
    friend class Bridge;
    using Slot=playback::mac_output::ProcessOutputSlot;
    struct Wake {
        Permit* exact;
        void operator()() const noexcept {exact->revoke();}
    };
    Permit(std::shared_ptr<detail::Scope> scope,Selected selected,Cookie cookie)
        :scope_(std::move(scope)),selected_(std::move(selected)),cookie_(std::move(cookie)),
         graphStop_(scope_->graph.lifetime,Wake{this}),outputStop_(selected_.output.lifetime,Wake{this}),
         visitStop_(scope_->visit.get_token(),Wake{this}) {}
    [[nodiscard]] bool matches(const Selected& s,const Cookie& c) const noexcept {
        return c && s==selected_ && c.get()==cookie_.get() &&
               !c.owner_before(cookie_) && !cookie_.owner_before(c);
    }
    [[nodiscard]] bool claim() noexcept {
        if(live_.stop_requested())return false;
        key_=Slot::claimTimeline(); // no second slot/fallback, never a UI-generated ID
        return key_!=0 && current(selected_,cookie_);
    }
    void revoke() noexcept {live_.request_stop();} // never releases process ownership
    const std::shared_ptr<detail::Scope> scope_;
    const Selected selected_;
    const Cookie cookie_;
    std::stop_source live_;
    std::uintptr_t key_{};
    std::stop_callback<Wake> graphStop_,outputStop_,visitStop_;
};

// One per dedicated Workspace graph visit. The supplied Current function
// runs only on the same serialized control owner and must not reenter it.
// retire() is an immediate cross-thread revoke; only Native Unit claims and
// drops shared ownership through its cold/no-create or positive-drain paths.
class Bridge final {
public:
    Bridge(native::route::Graph graph,Current current)
        :scope_(std::make_shared<detail::Scope>(std::move(graph),std::move(current))) {}
    Bridge(const Bridge&)=delete;
    Bridge& operator=(const Bridge&)=delete;
    ~Bridge(){retire();}
    [[nodiscard]] native::Acquire acquire() const {
        return [scope=std::weak_ptr<detail::Scope>(scope_)](const Selected& selected,const Cookie& cookie)
                -> std::shared_ptr<const native::ProcessPermit> {
            const auto s=scope.lock();
            if(!s || !s->held.expired() || !s->matches(selected,cookie))return {};
            auto permit=std::shared_ptr<Permit>(new Permit(s,selected,cookie));
            if(!permit->claim())return {};
            s->held=permit;
            return permit;
        };
    }
    // Exact revocation for source/route/graph handoff. A stale cookie cannot
    // invalidate a newer holder even if the same endpoint and session recur.
    [[nodiscard]] bool revokeExact(const Selected& selected,const Cookie& cookie) noexcept {
        if(const auto p=scope_->held.lock();p && p->matches(selected,cookie)) {
            p->revoke();return true;
        }
        return false;
    }
    void retire() noexcept {scope_->visit.request_stop();}
private:
    const std::shared_ptr<detail::Scope> scope_;
};
}
