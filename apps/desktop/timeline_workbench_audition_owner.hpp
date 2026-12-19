// SPDX-License-Identifier: MIT
// Non-GUI, serial Workbench orchestration. No files, device discovery or
// transport implementation; a route exists only if the host supplies it.
#pragma once
#include "apps/desktop/timeline_audition_intent.hpp"
#include "core/recording/checkpoint_sha256.hpp"
#include <mutex>

namespace voxgleam::desktop::timeline_workbench_audition {
namespace a=timeline_audition;
namespace wet=a::wet;

// Actual host-owned explicit selection. Equality includes the independently
// revocable lease, not just a UI row number. No default/fallback route.
struct Output {
    wet::Id enumeration{},endpoint{},grant{};
    unsigned rate{};
    std::stop_token lifetime;
    friend bool operator==(const Output&,const Output&)=default;
    [[nodiscard]] bool approved(unsigned required) const noexcept {
        return enumeration && endpoint && grant && rate==required &&
               lifetime.stop_possible() && !lifetime.stop_requested();
    }
};
struct Live {
    a::Snapshot timeline; // only window/rate/playhead; host owns the ONE absolute cursor
    std::optional<Output> selectedOutput;
    bool visible{};
};
// Every exact verified Wet lease has an independently revocable runtime
// witness. Tokens are from the authoritative lease owner, not a local token
// derived from ticket/endpoint/view state. The callback only polls revocation;
// all native metadata/file validation stays on the serialized worker.
struct SourceGrant {
    wet::WetIdentity exact;
    std::stop_token lifetime;
    friend bool operator==(const SourceGrant&,const SourceGrant&)=default;
    [[nodiscard]] bool live() const noexcept {
        return exact.exactLease && lifetime.stop_possible() && !lifetime.stop_requested();
    }
};
using SourceWitness=std::vector<SourceGrant>;
[[nodiscard]] inline bool witnessLive(const SourceWitness& proof) noexcept {
    return !proof.empty() && proof.size()<=timeline::maxSources && std::ranges::all_of(proof,&SourceGrant::live);
}
class Owner;
class Playback final {
public:
    const a::Ticket ticket;
    const Output exactOutput;
    const a::Frame begin;
    const std::shared_ptr<const wet::Preview> program;
    const std::stop_token visit,play;
    const SourceWitness source;
    [[nodiscard]] bool permitted() const noexcept {
        return program && visit.stop_possible() && play.stop_possible() && ticket.stop.stop_possible() &&
               !visit.stop_requested() && !play.stop_requested() && !ticket.stop.stop_requested() &&
               exactOutput.approved(ticket.rate) && witnessLive(source);
    }
private:
    friend class Owner;
    Playback(a::Ticket t,Output exact,a::Frame first,std::shared_ptr<const wet::Preview> p,
             std::stop_token v,std::stop_token playback,SourceWitness wetGrants)
        :ticket(std::move(t)),exactOutput(std::move(exact)),begin(first),
         program(std::move(p)),visit(std::move(v)),play(std::move(playback)),source(std::move(wetGrants)) {}
};

class Owner final {
public:
    struct Ports {
        // All callbacks use the SAME serialized host owner. Observe is a
        // fresh projection, not echoed request data or another playback cursor.
        std::function<Live()> observe;
        std::function<wet::Preview(const wet::Window&,std::stop_token)> render;
        // Independent exact-source/native lease recheck, not Window equality.
        // Return the exact existing tokens in Authority.wet order. Revoke
        // the applicable token independently on expiry, ungrant or renewal.
        std::function<std::optional<SourceWitness>(const wet::Authority&,std::stop_token)> current;
        // Silent seek of the common cursor; compare exact scope and prior frame.
        std::function<bool(const a::Ticket&,a::Frame prior,a::Frame next)> seek;
        // Only explicit Play reaches begin. Recheck permit before opening an
        // exact previously approved route; that route owns safe stop/drain.
        // Retain Playback until callbacks drain, even on a partial start failure.
        std::function<bool(const Playback&)> begin;
        // Report true only after exact native stop + drain (or never started).
        // Must not seek, restart, or stop another route. Failed close retains
        // immutable data and blocks reuse until positive close.
        std::function<bool(const Playback&)> close;
    };
    explicit Owner(Ports ports):ports_(std::move(ports)) {}
    Owner(const Owner&)=delete;
    Owner& operator=(const Owner&)=delete;
    ~Owner(){deny();} // route owner still retains its retired Playback through actual drain

    // These two methods can also be called on the GUI thread. deny() revokes
    // every permit immediately; schedule service() to settle during teardown.
    [[nodiscard]] a::Snapshot projection() const {
        if(visit_.stop_requested())return {};
        std::scoped_lock lock(publishedMutex_);
        return published_;
    }
    void deny() noexcept {visit_.request_stop();}

    // Remaining methods execute on the SAME serialized host owner. Call
    // service on every visibility, editor, media, cursor or endpoint update.
    void service() noexcept { (void)observeAndReconcile(); }

    [[nodiscard]] wet::Preview render(a::Ticket t) noexcept try {
        auto seen=observeAndReconcile();
        if(attempt_ || blocked_ || !currentTicket(t,seen) || t.request<=requestedThrough_ || !ports_.render)
            return {wet::Status::staleEdit};
        // One prepare ticket cannot be reinstalled after close or discard,
        // even if an injected caller has not yet signalled its stop token.
        requestedThrough_=t.request;
        auto result=ports_.render(t.window,t.stop);
        if(result.status!=wet::Status::ready)return result;
        if(!currentTicket(t,observeAndReconcile()) || !shape(t,result))return {wet::Status::staleEdit};
        auto seal=digest(result,t);
        if(!seal || !currentTicket(t,observeAndReconcile()))return {wet::Status::cancelled};
        attempt_.emplace(Attempt{t,result.authority,std::move(*seal),{},nullptr,{},{},{}});
        return result;
    } catch(...) {return {wet::Status::storageUnavailable};}

    void stage(a::Ticket t,wet::Preview result) noexcept try {
        auto seen=observeAndReconcile();
        if(!isAttempt(t) || attempt_->program || attempt_->rejected)return;
        if(blocked_ || !shape(t,result) || !seen.selectedOutput ||
           !seen.selectedOutput->approved(t.rate) ||
           attempt_->authority.window!=result.authority.window ||
           attempt_->authority.editor!=result.authority.editor || attempt_->authority.wet!=result.authority.wet ||
           digest(result,t)!=std::optional{attempt_->seal})
            {reject(t);return;}
        auto proof=verify(result.authority,t);
        if(!proof){reject(t);return;}
        const auto now=observeAndReconcile();
        if(!isAttempt(t) || !currentTicket(t,now))return;
        if(blocked_ || seen.selectedOutput!=now.selectedOutput || !now.selectedOutput ||
           !now.selectedOutput->approved(t.rate) || !witnessLive(*proof)) {reject(t);return;}
        attempt_->source=std::move(*proof);
        attempt_->program=std::make_shared<const wet::Preview>(std::move(result));
        attempt_->output=seen.selectedOutput;
        service();
    } catch(...) {reject(t);}

    [[nodiscard]] bool command(const a::Command& gesture) noexcept try {
        const auto& t=gesture.ticket;
        const auto seen=observeAndReconcile();
        if(!isAttempt(t) || !gesture.gesture || gesture.gesture<=attempt_->usedGesture)return false;
        // Consume the exact GUI intent before performing any side effect or
        // trying another check. Never let a stale, rejected or paused Play
        // become valid later merely because the cursor returned to its frame.
        attempt_->usedGesture=gesture.gesture;
        if(!attempt_->program || attempt_->rejected || blocked_ ||
           !currentTicket(t,seen) || attempt_->output!=seen.selectedOutput)return false;
        if(gesture.operation==a::Operation::pause) {
            if(!running_)return false;
            const auto closed=closeRunning();
            service();
            return closed;
        }
        // Do not silently move the current playhead to fit a stale gesture.
        if(running_ || seen.timeline.playhead!=gesture.observedPlayhead)return false;
        const auto target=t.window.extent;
        if(gesture.operation==a::Operation::seekBegin) {
            if(!ports_.seek || gesture.observedPlayhead==target.begin)return false;
            const auto sought=ports_.seek(t,gesture.observedPlayhead,target.begin);
            service();return sought;
        }
        if(gesture.operation!=a::Operation::play || !ports_.begin || !ports_.close ||
           gesture.observedPlayhead<target.begin || gesture.observedPlayhead>=target.end)return false;
        auto proof=verify(attempt_->authority,t);
        if(!proof || *proof!=attempt_->source) {reject(t);return false;}
        const auto now=observeAndReconcile();
        if(!isAttempt(t) || !attempt_->program || attempt_->rejected || !currentTicket(t,now) ||
           seen.selectedOutput!=now.selectedOutput || !now.selectedOutput ||
           !now.selectedOutput->approved(t.rate) || now.timeline.playhead!=gesture.observedPlayhead ||
           blocked_ || !witnessLive(*proof))return false;
        perPlay_.emplace();
        running_.emplace(Playback{t,*now.selectedOutput,gesture.observedPlayhead,attempt_->program,
                                  visit_.get_token(),perPlay_->get_token(),std::move(*proof)});
        if(!running_->permitted()) {
            perPlay_->request_stop();running_.reset();perPlay_.reset();reject(t);return false;
        }
        bool started=false;
        try {started=ports_.begin(*running_);} catch(...) {}
        if(!started) { (void)closeRunning();reject(t);return false; }
        service();
        return running_ && !blocked_ && running_->permitted();
    } catch(...) {reject(gesture.ticket);return false;}

    void discard(const a::Ticket& t) noexcept {
        if(isAttempt(t))attempt_.reset();
        if(running_ && running_->ticket==t && !blocked_)(void)closeRunning();
        service();
    }
    // A separate explicit action/recovery caller can retry only the same
    // retained close. It never restarts an output or reconstructs a grant.
    [[nodiscard]] bool retryClose() noexcept {
        if(!blocked_)return !running_;
        const auto closed=closeRunning();service();return closed;
    }

private:
    struct Attempt {
        a::Ticket ticket;
        wet::Authority authority;
        std::string seal;
        std::optional<Output> output;
        std::shared_ptr<const wet::Preview> program;
        bool rejected{};
        SourceWitness source;
        wet::Id usedGesture{};
    };
    [[nodiscard]] bool isAttempt(const a::Ticket& t) const noexcept {return attempt_ && attempt_->ticket==t;}
    [[nodiscard]] bool currentTicket(const a::Ticket& t,const Live& live) const noexcept {
        return !visit_.stop_requested() && live.visible && t.request && t.stop.stop_possible() && !t.stop.stop_requested() &&
               a::validSelection(live.timeline) && live.timeline.window==t.window && live.timeline.rate==t.rate;
    }
    [[nodiscard]] static bool shape(const a::Ticket& t,const wet::Preview& r) noexcept {
        const auto& mix=r.rendered;
        const auto range=t.window.extent;
        return r.status==wet::Status::ready && r.authority.window==t.window && r.authority.editor &&
               !r.authority.wet.empty() && r.authority.wet.size()<=timeline::maxSources &&
               mix.status==wet::mix::Status::ready && range.valid() &&
               mix.startFrame==range.begin && mix.frames==range.end-range.begin &&
               mix.frames<=a::Frame(t.rate)*app::maxSelectionSeconds &&
               mix.wav.size()==44u+6u*mix.frames &&
               std::ranges::equal(recording::pcm24::header(t.rate,2,static_cast<std::uint32_t>(6u*mix.frames)),
                                  std::span(mix.wav).first(44));
    }
    [[nodiscard]] std::optional<std::string> digest(const wet::Preview& preview,const a::Ticket& t) const {
        recording::recovery::Sha256 seal;
        auto rest=std::span(preview.rendered.wav);
        while(!rest.empty()) {
            if(visit_.stop_requested() || t.stop.stop_requested())return {};
            const auto count=std::min<std::size_t>(rest.size(),65536);
            seal.update(rest.first(count));rest=rest.subspan(count);
        }
        return seal.digest();
    }
    [[nodiscard]] std::optional<SourceWitness> verify(const wet::Authority& source,const a::Ticket& t) const noexcept try {
        if(visit_.stop_requested() || t.stop.stop_requested() || !ports_.current)return {};
        auto proof=ports_.current(source,t.stop);
        if(!proof || !witnessLive(*proof) || visit_.stop_requested() || t.stop.stop_requested() ||
           !std::ranges::equal(*proof,source.wet,std::ranges::equal_to{},&SourceGrant::exact,std::identity{}))return {};
        return proof;
    } catch(...) {return {};}
    [[nodiscard]] bool closeRunning() noexcept {
        if(!running_)return true;
        if(perPlay_)perPlay_->request_stop();
        bool closed=false;
        try {closed=ports_.close && ports_.close(*running_);} catch(...) {}
        blocked_=!closed;
        if(closed) {running_.reset();perPlay_.reset();}
        return closed;
    }
    void reject(const a::Ticket& t) noexcept {
        if(!isAttempt(t))return;
        if(running_ && !blocked_)(void)closeRunning();
        attempt_->program.reset();attempt_->rejected=true;
        service();
    }
    [[nodiscard]] Live observeAndReconcile() noexcept {
        Live now;
        try {if(!visit_.stop_requested() && ports_.observe)now=ports_.observe();} catch(...) {}
        now.timeline.transport.reset(); // owner alone publishes an exact ready/playing receipt
        if(attempt_ && !currentTicket(attempt_->ticket,now))attempt_.reset();
        if(attempt_ && attempt_->output &&
           (attempt_->output!=now.selectedOutput || !attempt_->output->approved(attempt_->ticket.rate) ||
            (attempt_->program && !witnessLive(attempt_->source)))) {
            attempt_->program.reset();attempt_->rejected=true;
        }
        if(running_ && !blocked_ && (!attempt_ || !attempt_->program || !running_->permitted() ||
            now.timeline.playhead>=running_->ticket.window.extent.end ||
            now.timeline.playhead<running_->ticket.window.extent.begin)) {
            if(!closeRunning() && attempt_)attempt_->rejected=true;
        }
        publish(now);return now;
    }
    void publish(const Live& live) noexcept {
        a::Snapshot projected=live.visible&&!visit_.stop_requested()?live.timeline:a::Snapshot{};
        if(live.visible && attempt_) {
            if(blocked_ || attempt_->rejected)projected.transport=a::Transport{attempt_->ticket,a::TransportState::rejected};
            else if(attempt_->program)projected.transport=a::Transport{
                attempt_->ticket,running_?a::TransportState::playing:a::TransportState::ready};
        }
        std::scoped_lock lock(publishedMutex_);
        published_=std::move(projected);
    }
    const Ports ports_;
    std::stop_source visit_; // visit may be revoked from the message thread
    std::optional<std::stop_source> perPlay_;
    std::optional<Attempt> attempt_;
    std::optional<Playback> running_;
    wet::Id requestedThrough_{};
    bool blocked_{};
    mutable std::mutex publishedMutex_;
    a::Snapshot published_;
};
}
