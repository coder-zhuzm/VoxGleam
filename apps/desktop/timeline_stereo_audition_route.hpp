// SPDX-License-Identifier: MIT
// Optional output-only composition boundary; contains no native device calls.
#pragma once
#include "apps/desktop/timeline_workbench_audition_owner.hpp"
#include "core/playback/mac_output_slot.hpp"
#include "core/playback/timeline_stereo_packet.hpp"
#include "core/rack/mac_endpoint_registry.hpp"
#include <type_traits>

namespace voxgleam::desktop::timeline_stereo_audition_route {
namespace owner=timeline_workbench_audition;
namespace packet=playback::timeline_stereo_packet;
namespace endpoints=rack::mac_endpoints;
using playback::mac_output::SubmitBlock;
using packet::Frame;

struct Graph {
    Frame graph{},session{},visit{};
    std::stop_token lifetime; // actual graph-exclusive/session authority, not an idle UI flag
    friend bool operator==(const Graph&,const Graph&)=default;
    [[nodiscard]] bool alive() const noexcept {
        return graph && session && visit && lifetime.stop_possible() && !lifetime.stop_requested();
    }
};
struct Reviewed {
    Graph authority;
    owner::Output output;
    endpoints::Endpoint endpoint; // exact listed output object, no default or text fallback
    friend bool operator==(const Reviewed&,const Reviewed&)=default;
};
struct Catalog {
    Graph authority;
    Frame enumeration{};
    endpoints::Snapshot listed;
    std::optional<Reviewed> reviewed;
};

class Callback;
class Route;
// Message/serialized owner sees one shared absolute timeline cursor. Before
// Play it's idle; while playing this same owner reads the selected cell. A
// cell never belongs to a second route. Its closed bit and bounded offset are
// one lock-free atomic, so an exact revoke fences every later cursor CAS.
class SharedTimelineCursor final {
    struct Cell {
        static constexpr Frame closed=Frame{1}<<63;
        static constexpr Frame mask=closed-1;
        const Frame origin;
        mutable packet::Epoch state;
        Cell(Frame first,Frame current):origin(first),state(current-first) {}
        [[nodiscard]] Frame frame() const noexcept {return origin+(state.load(std::memory_order_acquire)&mask);}
        [[nodiscard]] bool live() const noexcept {return !(state.load(std::memory_order_acquire)&closed);}
        void seal() const noexcept {state.fetch_or(closed,std::memory_order_acq_rel);}
        [[nodiscard]] bool commit(Frame prior,Frame next) const noexcept {
            if(prior<origin || next<=prior || next-origin>mask)return false;
            auto expected=prior-origin;
            return state.compare_exchange_strong(expected,next-origin,std::memory_order_acq_rel);
        }
    };
public:
    explicit SharedTimelineCursor(Frame initial=0):idle_(initial) {}
    SharedTimelineCursor(const SharedTimelineCursor&)=delete;
    SharedTimelineCursor& operator=(const SharedTimelineCursor&)=delete;
    [[nodiscard]] Frame current() const noexcept {return active_?active_->frame():idle_;}
    [[nodiscard]] bool seek(Frame observed,Frame next) noexcept {
        if(active_ || idle_!=observed)return false;
        idle_=next;return true;
    }
private:
    friend class Callback;
    friend class Route;
    [[nodiscard]] bool install(const std::shared_ptr<const Cell>& next,Frame seen) noexcept {
        if(active_ || !next || !next->live() || idle_!=seen || next->frame()!=seen)return false;
        active_=next;return true;
    }
    [[nodiscard]] bool release(const std::shared_ptr<const Cell>& exact) noexcept {
        if(!active_ || active_!=exact || active_->live())return false;
        idle_=active_->frame();active_.reset();return true;
    }
    Frame idle_{};
    std::shared_ptr<const Cell> active_;
};
struct Rendered {
    SubmitBlock disposition{SubmitBlock::drop};
    std::size_t committed{};
};

class Callback final {
    using Cell=SharedTimelineCursor::Cell;
    struct Stop {
        const Callback* exact{};
        void operator()() const noexcept {exact->revoke();}
    };
    using Listener=std::stop_callback<Stop>;
    struct FillFence {void operator()() const noexcept {}};
public:
    Callback(const Callback&)=delete;
    Callback& operator=(const Callback&)=delete;

    // Can be called by exact native callback invalidation or source/graph
    // authority, but never scoped to last-opened/global default output.
    void revoke() const noexcept {
        cell_->seal(); // transactional cursor invalidation before retiring bytes
        epoch_.store(0,std::memory_order_release);
    }
    // A backend translating a successful packet still checks this exact
    // cookie at actual submission. Do not submit when a new graph closed
    // the route after our CAS. Already committed cursor work is not rewound.
    [[nodiscard]] bool maySubmit() const noexcept {return allowed();}
    [[nodiscard]] Rendered render(std::span<float> left,std::span<float> right,unsigned rate) const noexcept {
        return renderAtCommit(left,right,rate,FillFence{});
    }
    // Synthetic race hook only. A real callback calls render() and translates
    // audio/silence/drop immediately, never submits before this gate returns.
    template<class AfterFill>
        requires std::is_nothrow_invocable_v<AfterFill>
    [[nodiscard]] Rendered renderAtCommit(std::span<float> left,std::span<float> right,
                                          unsigned rate,AfterFill afterFill) const noexcept {
        if(!allowed() || busy_.test_and_set(std::memory_order_acquire))return {};
        struct Guard {std::atomic_flag& busy;~Guard(){busy.clear(std::memory_order_release);}} unlock{busy_};
        if(!allowed())return {};
        const auto prior=cell_->frame();
        if(prior>=selection_->extent().end)return {}; // never loop, rewind or submit again
        auto cursor=packet::Cursor{prior};
        const auto result=selection_->fill(left,right,rate,cursor);
        if(!result.canSubmit() || !result.frames)return {};
        std::invoke(std::move(afterFill));
        if(!allowed() || !cell_->commit(prior,cursor.next)) {
            // We only clear buffers after the packet filler accepted them as
            // bounded/owned and disjoint from immutable input. An already
            // stale callback never writes through its passed output pointers.
            std::ranges::fill(left,0.f);std::ranges::fill(right,0.f);return {};
        }
        // CAS is the commit point. Do not claim recall of a packet that
        // committed before a racing revoke or has entered a native queue.
        return {SubmitBlock::audio,result.frames};
    }
private:
    friend class Route;
    Callback(owner::Playback play,Reviewed route,Frame generation)
        : play_(std::move(play)),route_(std::move(route)),
          cell_(std::make_shared<const Cell>(play_.ticket.window.extent.begin,play_.begin)),epoch_(generation) {
        const auto& range=play_.ticket.window.extent;
        selection_=packet::Selection::bind(play_.program->rendered.wav,{range.begin,range.end},
                                           play_.ticket.rate,epoch_,generation);
        // Native Wet/graph/endpoint witnesses invalidate the same atomic
        // commit cell. These stop callbacks do bounded atomic operations
        // only. GUI/owner Play stop states remain poll-only. Listener setup
        // and teardown are on the non-audio lifecycle owner.
        for(std::size_t i=0;i<play_.source.size();++i)
            wet_[i]=std::make_unique<Listener>(play_.source[i].lifetime,Stop{this});
        graph_=std::make_unique<Listener>(route_.authority.lifetime,Stop{this});
        output_=std::make_unique<Listener>(route_.output.lifetime,Stop{this});
    }
    [[nodiscard]] bool proof() const noexcept {
        return play_.permitted() && route_.authority.alive() && selection_ &&
               selection_->permitted() && cell_->live();
    }
    [[nodiscard]] bool allowed() const noexcept {
        return armed_.load(std::memory_order_acquire) && proof();
    }
    [[nodiscard]] bool arm() noexcept {
        if(!proof())return false;
        armed_.store(true,std::memory_order_release);
        return allowed();
    }
    [[nodiscard]] bool matches(const owner::Playback& p) const noexcept {
        return p.ticket==play_.ticket && p.play==play_.play && p.exactOutput==play_.exactOutput &&
               p.visit==play_.visit && p.program==play_.program && p.source==play_.source;
    }
    const owner::Playback play_;
    const Reviewed route_;
    const std::shared_ptr<const Cell> cell_;
    mutable packet::Epoch epoch_;
    std::optional<packet::Selection> selection_;
    std::atomic_bool armed_{};
    static_assert(std::atomic_bool::is_always_lock_free);
    mutable std::atomic_flag busy_{};
    std::array<std::unique_ptr<Listener>,timeline::maxSources> wet_;
    std::unique_ptr<Listener> graph_,output_;
};

class Route final {
public:
    using Cookie=std::shared_ptr<const Callback>; // retained by adapter/driver through confirmed drain
    struct Ports {
        // Actual reviewed graph + exact output-only inventory, never a new
        // route authority minted from row labels, numeric defaults or a file.
        std::function<Catalog()> current;
        // Only reached by exact Owner Play. Driver retains the cookie even on
        // partial open; it must use the supplied endpoint and exclusive graph.
        // Before return, no packet is armed. Do not change rate/default or open inputs.
        std::function<bool(const Reviewed&,const Cookie&)> begin;
        // True means actual stop, callback unregistration and positive drain,
        // or this exact driver never acquired anything. False quarantines it.
        std::function<bool(const Reviewed&,const Cookie&)> drain;
    };
    Route(SharedTimelineCursor& cursor,Ports ports):cursor_(cursor),ports_(std::move(ports)) {}
    Route(const Route&)=delete;
    Route& operator=(const Route&)=delete;
    ~Route(){if(held_)held_->revoke();} // containing owner must await positive drain, never fake detach

    [[nodiscard]] bool begin(const owner::Playback& play) noexcept try {
        if(held_ || !ports_.current || !ports_.begin || !ports_.drain ||
           !play.permitted() || play.begin!=cursor_.current())return false;
        const auto seen=fresh(play);
        if(!seen)return false;
        const auto stamp=next();
        if(!stamp)return false;
        auto context=std::shared_ptr<Callback>(new Callback(play,*seen,stamp));
        if(!context->proof() || !cursor_.install(context->cell_,play.begin))return false;
        held_=context; // retained before any attempt, including a partial failed start
        bool started=false;
        try {started=ports_.begin(*seen,held_);}catch(...) {}
        if(!started || fresh(play)!=seen || !context->arm()) {
            // Workbench Owner's paired close call handles actual drain, even
            // when begin returned false after a partially opened exact route.
            context->revoke();return false;
        }
        return true;
    } catch(...) {if(held_)held_->revoke();return false;}

    [[nodiscard]] bool close(const owner::Playback& exact) noexcept {
        if(!held_)return true; // no start attempt was ever associated here
        if(!held_->matches(exact))return false;
        held_->revoke();
        // The matching Workbench owner must spend its per-Play lifetime
        // before positive detach. A captured still-live Play is not a new
        // authorization simply because somebody tried to close its route.
        if(!exact.play.stop_requested())return false;
        bool drained=false;
        try {drained=ports_.drain && ports_.drain(held_->route_,held_);}catch(...) {}
        if(!drained || !cursor_.release(held_->cell_))return false;
        held_.reset();return true;
    }
    // Serialized graph/selection change notification. Does not start, drain,
    // reroute or poll hardware from the callback. Workbench service handles close.
    void revalidate() noexcept {
        if(!held_)return;
        try {if(fresh(held_->play_)!=held_->route_)held_->revoke();}catch(...) {held_->revoke();}
    }
    [[nodiscard]] bool occupied() const noexcept {return bool(held_);}
    // On the same serialized owner, project a revoked installed route as
    // unavailable so Workbench service invokes only its exact close.
    [[nodiscard]] bool invalidated() const noexcept {return held_ && !held_->proof();}
private:
    [[nodiscard]] std::optional<Reviewed> fresh(const owner::Playback& p) const {
        if(!p.permitted() || !ports_.current)return {};
        const auto live=ports_.current();
        if(!live.reviewed || !live.authority.alive() || live.reviewed->authority!=live.authority ||
           live.authority.visit!=p.ticket.window.owner || !live.enumeration ||
           live.reviewed->output!=p.exactOutput || live.enumeration!=p.exactOutput.enumeration)return {};
        const auto& e=live.reviewed->endpoint;
        using endpoints::Transport;
        if(e.object!=p.exactOutput.endpoint || e.output.channels!=2 || e.rate!=p.ticket.rate ||
           (e.transport!=Transport::builtIn && e.transport!=Transport::usb && e.transport!=Transport::bluetooth) ||
           !live.listed.retain(endpoints::Side::output,&e))return {};
        return live.reviewed;
    }
    [[nodiscard]] static Frame next() noexcept {
        auto old=sequence_.load(std::memory_order_relaxed);
        while(old!=std::numeric_limits<Frame>::max())
            if(sequence_.compare_exchange_weak(old,old+1,std::memory_order_relaxed))return old+1;
        return 0;
    }
    SharedTimelineCursor& cursor_;
    const Ports ports_;
    Cookie held_;
    inline static packet::Epoch sequence_{};
};
}
