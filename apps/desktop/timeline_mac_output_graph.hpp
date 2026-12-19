// SPDX-License-Identifier: MIT
// Optional output-only chooser/graph coordinator; no native calls here.
#pragma once
#include "apps/desktop/timeline_mac_output_slot_bridge.hpp"
#include <mutex>

namespace voxgleam::desktop::timeline_mac_output_graph {
namespace slot=timeline_mac_output_slot;
namespace native=slot::native;
namespace route=native::route;
namespace ep=route::endpoints;
using route::Frame;
using native::Cookie;
using native::Selected;
enum class Review { open, refresh };
enum class MenuStatus { ready, unavailable, cancelled, refused };
struct RowKey {
    Frame list{},item{};
    friend bool operator==(const RowKey&,const RowKey&)=default;
};
struct Row {
    RowKey key;
    std::string name; // display only; never an address/default identifier
    unsigned rate{};
    ep::Transport transport{ep::Transport::other};
};
struct Menu {
    MenuStatus status{MenuStatus::refused};
    Frame generation{};
    std::vector<Row> choices;
};
using Inventory=std::function<ep::Snapshot(std::stop_token)>;

class Coordinator final {
    struct UpstreamRevocation {
        Coordinator* lease;
        void operator()() const noexcept {lease->retire();}
    };
public:
    // actual is existing Workbench-exclusive graph authority, NOT a guessed
    // idle button, device row, or ticket created from an input stream.
    Coordinator(route::Graph actual,unsigned projectRate,Inventory inventory)
        :graph_{actual.graph,actual.session,actual.visit,visit_.get_token()},
         inventory_(std::move(inventory)),rate_(projectRate),upstream_(actual.lifetime,UpstreamRevocation{this}) {
        if(!actual.alive())retire();
    }
    Coordinator(const Coordinator&)=delete;
    Coordinator& operator=(const Coordinator&)=delete;
    ~Coordinator(){retire();} // close of admitted route is still the external owner's responsibility
    [[nodiscard]] route::Graph graph() const noexcept {return graph_;}
    // Immediate cross-thread seal, before publishing a replacement visit or
    // closing the GUI. Other methods run on the SAME serialized owner.
    void retire() noexcept {visit_.request_stop();}
    // GUI-safe fence for edit/adopt/replace, not a permanent visit revoke.
    // Successive calls are harmless. The mutex covers only small control
    // state and bounded cookie atomics, NEVER SDK methods or callback reads.
    void sealForEdit() noexcept {
        std::scoped_lock lock(fence_);
        suspended_=true;
        if(inFlight_)inFlight_->revoke();
    }
    // Serialized worker: only once the new editor/media projection is
    // published and the previous native attempt has positively drained.
    [[nodiscard]] bool resumeAfterEdit() noexcept {
        std::scoped_lock lock(fence_);
        if(bound_ || inFlight_ || !graph_.alive())return false;
        suspended_=false;return true;
    }

    [[nodiscard]] Menu review(Review event,bool explicitPress,std::stop_token stop={}) noexcept try {
        if(!explicitPress || !graph_.alive() || !inventory_ ||
           (event==Review::open && open_) || (event==Review::refresh && !open_) ||
           (event!=Review::open && event!=Review::refresh))return {};
        if(stop.stop_requested())return {MenuStatus::cancelled,0,{}};
        const auto visit=next();
        if(!visit)return {};
        auto raw=inventory_(stop); // only explicit Open or Refresh reaches injection
        if(stop.stop_requested() || !graph_.alive())return {MenuStatus::cancelled,0,{}};
        // Refresh invalidates the old row keys; an unavailable list never
        // auto-picks a prior output. Confirmed cancellation is not a scan.
        if(!raw.ok || raw.rows.size()>4096) {
            open_=true;menuGeneration_=visit;listed_.reset();
            clearChoice();return {MenuStatus::unavailable,visit,{}};
        }
        auto listed=std::make_shared<ep::Snapshot>();
        listed->ok=true;
        for(const auto& row:raw.rows) {
            if(!eligible(row,rate_) || raw.lookup(ep::Side::output,row.object)!=&row)continue;
            auto output=row;output.input={}; // never project injected input metadata
            listed->rows.push_back(std::move(output));
        }
        if(stop.stop_requested() || !graph_.alive())return {MenuStatus::cancelled,0,{}};
        if(choice_ && !listed->retain(ep::Side::output,&choice_->review.endpoint))clearChoice();
        Menu menu{MenuStatus::ready,visit,{}};
        menu.choices.reserve(listed->rows.size());
        for(const auto& e:listed->rows)
            menu.choices.push_back({{visit,menu.choices.size()+1},e.name,e.rate,e.transport});
        open_=true;menuGeneration_=visit;listed_=std::move(listed);
        return menu;
    } catch(...) {listed_.reset();clearChoice();return {MenuStatus::unavailable,0,{}};}

    // Picker dismiss has no output/transport side effect. Selection is
    // committed only by choose(), not by a one-row list or displaying it.
    void dismiss() noexcept {open_=false;menuGeneration_=0;listed_.reset();}
    [[nodiscard]] bool choose(RowKey key,bool explicitPress) noexcept try {
        if(!explicitPress || !open_ || !graph_.alive() || !listed_ || !key.item ||
           key.list!=menuGeneration_ || key.item>listed_->rows.size())return false;
        const auto& e=listed_->rows[static_cast<std::size_t>(key.item-1)];
        if(!eligible(e,rate_) || !listed_->retain(ep::Side::output,&e))return false;
        const auto generation=next();
        if(!generation)return false;
        std::stop_source output;
        Choice next{std::move(output),listed_,{}};
        next.review={graph_,{key.list,e.object,generation,e.rate,next.life.get_token()},e};
        if(!graph_.alive())return false;
        clearChoice(); // exact prior output lifetime seals old route BEFORE publishing new grant
        choice_=std::move(next);
        dismiss();
        return true;
    } catch(...) {return false;}

    // On project/media rate change, do not resample or reuse the prior row.
    // Neither this nor a getter touches a device inventory.
    void projectRate(unsigned rate) noexcept {
        if(rate_==rate)return;
        rate_=rate;dismiss();clearChoice();
    }
    void forgetOutput() noexcept {clearChoice();}
    [[nodiscard]] std::optional<native::route::owner::Output> selected() const noexcept {
        if(!liveChoice() || !playbackAllowed())return {};
        return choice_->review.output;
    }
    [[nodiscard]] route::Catalog catalog() const {
        if(!liveChoice() || !playbackAllowed())return {graph_,0,{},{}};
        return {graph_,choice_->review.output.enumeration,*choice_->listed,choice_->review};
    }

    // Invoke only from route::Route begin/drain, already downstream of
    // exact Owner Play. A chooser review/selection cannot reach this port.
    // This typed pending route is the authorization for Bridge's guard.
    template<class Begin>
    [[nodiscard]] bool beginExact(const Selected& seen,const Cookie& cookie,Begin&& nativeBegin) noexcept try {
        if(bound_ || !cookie || !liveChoice() || seen!=choice_->review)return false;
        {
            std::scoped_lock lock(fence_);
            if(suspended_ || !liveChoice())return false;
            bound_.emplace(Bound{seen,cookie}); // includes partial-start attempts until positive drain
            inFlight_=cookie;
        }
        // The bridge checks permits() again before acquiring and the native
        // route can't arm a cookie sealed while an attempt was being queued.
        return std::invoke(std::forward<Begin>(nativeBegin),seen,cookie);
    } catch(...) {return false;}
    [[nodiscard]] bool permits(const Selected& seen,const Cookie& cookie) const noexcept {
        return bound_ && bound_->selected==seen && exact(bound_->cookie,cookie) &&
               liveChoice() && seen==choice_->review && playbackAllowed();
    }
    template<class Drain>
    [[nodiscard]] bool drainExact(const Selected& prior,const Cookie& cookie,Drain&& nativeDrain) noexcept try {
        if(!bound_)return true; // nothing in this graph ever began/partially opened
        if(bound_->selected!=prior || !exact(bound_->cookie,cookie))return false;
        if(!std::invoke(std::forward<Drain>(nativeDrain),prior,cookie))return false;
        const std::scoped_lock lock(fence_);
        inFlight_.reset();bound_.reset();return true;
    } catch(...) {return false;}
private:
    struct Choice {
        std::stop_source life;
        std::shared_ptr<const ep::Snapshot> listed;
        Selected review;
    };
    struct Bound {Selected selected;Cookie cookie;};
    static bool exact(const Cookie& lhs,const Cookie& rhs) noexcept {
        return lhs && rhs && lhs.get()==rhs.get() && !lhs.owner_before(rhs) && !rhs.owner_before(lhs);
    }
    static bool eligible(const ep::Endpoint& e,unsigned rate) noexcept {
        using ep::Transport;
        return e.object && e.output.channels==2 && e.rate==rate && (rate==44100 || rate==48000) &&
               !e.name.empty() && !e.uid.empty() && e.uid.find('\0')==std::string::npos &&
               (e.transport==Transport::builtIn || e.transport==Transport::usb || e.transport==Transport::bluetooth);
    }
    [[nodiscard]] bool playbackAllowed() const noexcept {
        std::scoped_lock lock(fence_);
        return !suspended_;
    }
    [[nodiscard]] bool liveChoice() const noexcept {
        return graph_.alive() && choice_ && choice_->review.output.approved(rate_);
    }
    void clearChoice() noexcept {
        if(choice_)choice_->life.request_stop();
        choice_.reset();
    }
    [[nodiscard]] Frame next() noexcept {
        if(sequence_==std::numeric_limits<Frame>::max())return 0;
        return ++sequence_;
    }
    std::stop_source visit_;
    const route::Graph graph_;
    const Inventory inventory_;
    unsigned rate_{};
    Frame sequence_{},menuGeneration_{};
    bool open_{};
    std::shared_ptr<const ep::Snapshot> listed_;
    std::optional<Choice> choice_;
    std::optional<Bound> bound_; // serialized worker alone
    mutable std::mutex fence_;
    Cookie inFlight_;
    bool suspended_{};
    std::stop_callback<UpstreamRevocation> upstream_;
};

// Bind the already exclusive graph into the real process-slot bridge. A
// destroyed coordinator can never be replaced by a new grant with this guard.
[[nodiscard]] inline slot::Current processGuard(const std::shared_ptr<Coordinator>& graph) {
    return [weak=std::weak_ptr<Coordinator>(graph)](const Selected& exact,const Cookie& cookie) {
        const auto scope=weak.lock();return scope && scope->permits(exact,cookie);
    };
}

template<class NativeOutput>
[[nodiscard]] route::Route::Ports routePorts(std::shared_ptr<Coordinator> graph,std::shared_ptr<NativeOutput> output) {
    if(!graph || !output)return {};
    return {
        [graph]{return graph->catalog();},
        [graph,output](const Selected& exact,const Cookie& cookie) {
            return graph->beginExact(exact,cookie,[&](const auto& s,const auto& c){return output->begin(s,c);});
        },
        [graph,output](const Selected& exact,const Cookie& cookie) {
            return graph->drainExact(exact,cookie,[&](const auto& s,const auto& c){return output->drain(s,c);});
        }
    };
}
}
