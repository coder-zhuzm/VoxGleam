// SPDX-License-Identifier: MIT
#pragma once
#include "apps/desktop/timeline_wet_window.hpp"
#include <atomic>

namespace voxgleam::desktop::timeline_audition {
namespace wet=timeline_wet_window;
using wet::Frame;
using wet::Window;

// The stop state distinguishes requests across view lifetimes as well as
// successive presses in one view. The host owns any staged transport.
struct Ticket {
    Window window;
    unsigned rate{};
    std::stop_token stop;
    wet::Id request{}; // monotonic across panel lifetimes
    friend bool operator==(const Ticket&,const Ticket&)=default;
};
enum class TransportState { ready, playing, rejected };
struct Transport {
    Ticket ticket;
    TransportState state{};
};
struct Snapshot {
    Window window;
    unsigned rate{};
    Frame playhead{}; // the host's shared ABSOLUTE timeline frame
    std::optional<Transport> transport;
};
[[nodiscard]] inline bool sameSelection(const Snapshot& a,const Snapshot& b) noexcept {
    return a.window==b.window && a.rate==b.rate;
}
[[nodiscard]] inline bool validSelection(const Snapshot& s) noexcept {
    const auto& v=s.window.editor;
    const auto& r=s.window.extent;
    return s.window.owner && s.window.selection && v.instance && v.revision && v.media &&
           timeline_project_actions::s::d::wire::nonzero(v.project) &&
           (s.rate==44100 || s.rate==48000) && r.valid() &&
           r.end-r.begin<=Frame(s.rate)*app::maxSelectionSeconds;
}
enum class Operation { seekBegin, play, pause };
struct Command {
    Ticket ticket;
    Operation operation{};
    Frame observedPlayhead{};
    wet::Id gesture{}; // zero is a passive projection, never dispatchable
};
enum class Notice { idle, rendering, staging, ready, playing, changed, cancelled,
                    unavailable, invalid, mixRejected, transportRejected, busy };

class State final {
public:
    State()=default;
    State(const State&)=delete;
    State& operator=(const State&)=delete;
    ~State(){(void)cancel();}

    // Owner thread only. Normal position updates never reset a preview;
    // replacing the editor/media/selection/rate retires it before use.
    [[nodiscard]] std::optional<Ticket> refresh(Snapshot next) noexcept {
        const auto changed=!sameSelection(now_,next);
        now_=std::move(next);
        if(changed) {
            if(ticket_)return cancel(Notice::changed);
            notice_=Notice::idle;
        }
        const auto shown=phase_==Phase::rendering?std::optional<TransportState>{}:observed();
        if(shown==TransportState::rejected || (phase_==Phase::staging && shown==TransportState::playing))
            return cancel(Notice::transportRejected); // staging may never acknowledge playback
        if(shown) {
            phase_=Phase::installed;
            notice_=*shown==TransportState::playing?Notice::playing:Notice::ready;
        } else if(phase_==Phase::installed) return cancel(Notice::changed);
        return {};
    }

    [[nodiscard]] std::optional<Ticket> begin() {
        if(ticket_ || !validSelection(now_))return {};
        const auto serial=nextRequest();
        if(!serial)return {};
        source_.emplace();
        ticket_.emplace(Ticket{now_.window,now_.rate,source_->get_token(),serial});
        issued_=0;
        phase_=Phase::rendering;notice_=Notice::rendering;
        return ticket_;
    }
    struct Completion { bool stage{}; std::optional<Ticket> retired; };
    [[nodiscard]] Completion complete(const Ticket& ticket,const wet::Preview& result) noexcept {
        if(phase_!=Phase::rendering || ticket_!=ticket || ticket.stop.stop_requested())return {};
        using S=wet::Status;
        if(result.status!=S::ready) {
            const auto note=result.status==S::cancelled?Notice::cancelled:
                            result.status==S::staleEdit?Notice::changed:
                            result.status==S::invalidExtent?Notice::invalid:
                            result.status==S::mixRejected?Notice::mixRejected:Notice::unavailable;
            return {false,cancel(note)};
        }
        const auto& w=ticket.window.extent;
        const auto count=w.end-w.begin; // begin() checked bounds and rate
        const auto bytes=static_cast<std::uint32_t>(count*6u);
        const auto header=recording::pcm24::header(ticket.rate,2,bytes);
        const auto& wave=result.rendered;
        if(result.authority.window!=ticket.window || !result.authority.editor || result.authority.wet.empty() ||
           wave.status!=wet::mix::Status::ready || wave.startFrame!=w.begin || wave.frames!=count ||
           wave.wav.size()!=header.size()+bytes || !std::ranges::equal(header,std::span(wave.wav).first(header.size())))
            return {false,cancel(Notice::unavailable)};
        // The GUI accepts shape only. The owning transport must independently
        // validate the worker's exact lease authority with a live Observation.
        phase_=Phase::staging;notice_=Notice::staging;
        return {true,{}};
    }
    [[nodiscard]] std::optional<Ticket> fail(const Ticket& ticket,Notice why) noexcept {
        if(ticket_!=ticket)return {};
        return cancel(why);
    }
    [[nodiscard]] std::optional<Ticket> cancel(Notice why=Notice::cancelled) noexcept {
        const auto retired=std::exchange(ticket_,std::nullopt);
        phase_=Phase::idle;notice_=why;
        if(source_)source_->request_stop();
        source_.reset();
        return retired;
    }
    [[nodiscard]] std::optional<Command> command(Operation op) const noexcept {
        if(phase_!=Phase::installed || !ticket_ || ticket_->stop.stop_requested())return {};
        const auto state=observed();
        if(op==Operation::pause && state==TransportState::playing)return Command{*ticket_,op,now_.playhead};
        if(state!=TransportState::ready)return {};
        if(op==Operation::seekBegin && now_.playhead!=ticket_->window.extent.begin)
            return Command{*ticket_,op,now_.playhead};
        if(op==Operation::play && now_.playhead>=ticket_->window.extent.begin &&
           now_.playhead<ticket_->window.extent.end)return Command{*ticket_,op,now_.playhead};
        return {};
    }
    // Button paint calls command() only. A real GUI action calls issue()
    // once; the serial owner consumes that ordinal even if the command loses
    // a scope/playhead/lease race. Old Play cannot reopen at the same cursor.
    [[nodiscard]] std::optional<Command> issue(Operation op) noexcept {
        auto intent=command(op);
        if(!intent || issued_==std::numeric_limits<wet::Id>::max())return {};
        intent->gesture=++issued_;
        return intent;
    }
    [[nodiscard]] bool busy() const noexcept {return bool(ticket_);}
    [[nodiscard]] Notice notice() const noexcept {return notice_;}
    [[nodiscard]] const Snapshot& snapshot() const noexcept {return now_;}
private:
    enum class Phase { idle, rendering, staging, installed };
    [[nodiscard]] std::optional<TransportState> observed() const noexcept {
        if(ticket_ && now_.transport && now_.transport->ticket==ticket_)return now_.transport->state;
        return {};
    }
    [[nodiscard]] static wet::Id nextRequest() noexcept {
        auto prior=request_.load(std::memory_order_relaxed);
        while(prior!=std::numeric_limits<wet::Id>::max())
            if(request_.compare_exchange_weak(prior,prior+1,std::memory_order_relaxed))return prior+1;
        return 0;
    }
    inline static std::atomic<wet::Id> request_{};
    wet::Id issued_{};
    Snapshot now_{};
    Notice notice_{Notice::idle};
    Phase phase_{Phase::idle};
    std::optional<std::stop_source> source_;
    std::optional<Ticket> ticket_;
};
}
