#pragma once
#include "core/routing/external_stream_sink.hpp"
#include "core/routing/take_graph.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <utility>

namespace voxgleam::routing::output_page {

using Id=rack::Id;
namespace x=external_sink;
namespace rec=recording;

enum class Format { unknown, verified, mismatch };
enum class OutputHealth {
    unavailable, preparing, readyMuted, priming, rendering,
    disconnected, badFormat, unverified, badClock, overflow, underflow,
    badBlock, sourceLost, awaitingDrain, stopped
};
enum class TakeState { idle, queued, recording, stopping, writing, saved, failed, noFrames };
enum class RawState { none, pinned, preserved, notCommitted };

struct Local {
    Id revision{}, source{};
    unsigned rate{};
    bool captureReady{}, monitorReady{}, folderChosen{};
    BusControls monitor;
    bool earVoice{};
    BusMeter meter;
};
struct External {
    Id revision{}, source{};
    Format format{};
    x::View transport;
    BusControls stream;
    BusMeter meter;
};
struct Take {
    Id revision{}, request{}, source{};
    TakeState state{};
    rec::Tracks pinned;
    std::uint64_t first{},end{},frames{};
    rec::TakeStatus writer{rec::TakeStatus::noFrames};
    bool originalMono{};
};
struct Observation {
    Local local;
    External external;
    Take take;
};
struct View {
    bool synthetic{}, mayRecord{}, mayStop{}, mayChooseFolder{}, monitorReady{}, streamReady{};
    Observation seen;
    OutputHealth external;
    RawState raw;
    DualControls controls;
    BusMeter monitor, stream;
};

inline bool busy(TakeState p) noexcept {
    return p==TakeState::queued || p==TakeState::recording ||
           p==TakeState::stopping || p==TakeState::writing;
}
inline bool complete(const Take& t) noexcept {
    return t.request && t.source && t.state==TakeState::saved &&
           t.writer==rec::TakeStatus::published && t.frames && t.end>=t.first &&
           t.end-t.first==t.frames && (!t.pinned.raw || t.originalMono);
}
inline bool sameTracks(rec::Tracks a,rec::Tracks b) noexcept {
    return a.raw==b.raw && a.dry==b.dry && a.wet==b.wet && a.mix==b.mix;
}
inline bool anyTracks(rec::Tracks a) noexcept { return a.raw || a.dry || a.wet || a.mix; }
inline bool rateReady(const Local& a) noexcept {
    return a.source && a.captureReady && (a.rate==44100 || a.rate==48000);
}
inline OutputHealth health(const External& e,const Local& l) noexcept {
    if(!e.revision) return OutputHealth::unavailable;
    const auto& t=e.transport;
    // Concrete evidence outranks a generic "open not confirmed"; don't call
    // queue-servo ppm a hardware drift error or assume a format mismatch.
    switch(t.reason) {
        case x::Fault::targetLost: return OutputHealth::disconnected;
        case x::Fault::sourceLost: return OutputHealth::sourceLost;
        case x::Fault::badClock: return OutputHealth::badClock;
        case x::Fault::queueOverflow: return OutputHealth::overflow;
        case x::Fault::queueUnderflow: return OutputHealth::underflow;
        case x::Fault::badBuffer: case x::Fault::badSamples: return OutputHealth::badBlock;
        case x::Fault::userStopped:
            return t.phase==x::Phase::needsDrain?OutputHealth::awaitingDrain:OutputHealth::stopped;
        default: break;
    }
    if(e.format==Format::mismatch) return OutputHealth::badFormat;
    if(t.reason==x::Fault::unverifiedOpen) return OutputHealth::unverified;
    if(t.phase==x::Phase::needsDrain) return OutputHealth::awaitingDrain;
    if(t.phase==x::Phase::idle || !t.epoch) return OutputHealth::unavailable;
    if(!rateReady(l) || e.source!=l.source) return OutputHealth::sourceLost;
    if(t.phase==x::Phase::opening) return OutputHealth::preparing;
    if(e.format!=Format::verified) return OutputHealth::unverified;
    if(t.phase==x::Phase::readyMuted) return OutputHealth::readyMuted;
    if(t.phase==x::Phase::priming) return OutputHealth::priming;
    return OutputHealth::rendering;
}
inline bool allowsOutput(OutputHealth h) noexcept {
    return h==OutputHealth::readyMuted || h==OutputHealth::priming || h==OutputHealth::rendering;
}
inline bool validBus(BusControls b) noexcept {
    return std::isfinite(b.gain) && b.gain>=0.f && b.gain<=2.f;
}
inline BusMeter meter(BusMeter m) noexcept {
    if(!m.active || !std::isfinite(m.peak)) return {};
    m.peak=std::clamp(m.peak,0.f,1.f);
    return m;
}
inline View project(Observation s,bool syntheticActions=false) noexcept {
    if(s.take.state==TakeState::saved && !complete(s.take)) {
        s.take.state=TakeState::failed;
        s.take.frames=0;
        s.take.writer=rec::TakeStatus::writeFailed;
    }
    const auto h=health(s.external,s.local);
    const bool source=rateReady(s.local);
    const bool taking=busy(s.take.state);
    const bool currentTake=s.take.source==s.local.source && s.take.request;
    const bool localReady=source && s.local.monitorReady;
    const bool externalReady=allowsOutput(h);
    const auto localControls=localReady && validBus(s.local.monitor)?s.local.monitor:BusControls{};
    const auto streamControls=externalReady && validBus(s.external.stream)?s.external.stream:BusControls{};
    const auto raw=!s.take.pinned.raw?RawState::none:complete(s.take)?RawState::preserved:
                    taking?RawState::pinned:RawState::notCommitted;
    return {syntheticActions,syntheticActions && source && s.local.folderChosen && !taking,
            syntheticActions && source && currentTake &&
                (s.take.state==TakeState::queued || s.take.state==TakeState::recording),
            syntheticActions && !taking,syntheticActions && localReady,syntheticActions && externalReady,
            s,h,raw,
            {localControls,streamControls,localControls.enabled && s.local.earVoice},
            localReady?meter(s.local.meter):BusMeter{},externalReady?meter(s.external.meter):BusMeter{}};
}

enum class Intent { folder, record, stop, monitor, stream };
struct Command {
    Intent what{};
    Id source{}, endpoint{}, take{};
    rec::Tracks tracks;
    BusControls bus;
    bool earVoice{};
};

// A bounded, concrete synthetic mailbox. No callback/virtual device/real
// owner function is injectable. The software fixture pulls drafts and
// publishes its own simulated observations. Separate slots keep each bus
// independent. All methods run on the fixture owner / UI message thread.
class FixtureOwner final {
public:
    [[nodiscard]] Observation view() const noexcept { return reported_; }

    bool observe(Local s) noexcept {
        if(!s.revision || s.revision<=reported_.local.revision ||
           (s.source && s.source<latestSource_)) return false;
        if(s.source>latestSource_) {latestSource_=s.source; sourceRetired_=false;}
        if(sourceRetired_ && rateReady(s)) return false;
        if(latestSource_ && !rateReady(s)) sourceRetired_=true;
        reported_.local=s; return true;
    }
    bool observe(External s) noexcept {
        const auto id=s.transport.epoch;
        if(!s.revision || s.revision<=reported_.external.revision ||
           (id && id<latestExternal_)) return false;
        if(id>latestExternal_) {latestExternal_=id; externalRetired_=false;}
        if(externalRetired_ && allowsOutput(health(s,reported_.local))) return false;
        if(latestExternal_ && (!id || s.transport.phase==x::Phase::needsDrain ||
                              s.transport.reason!=x::Fault::none)) externalRetired_=true;
        reported_.external=s; return true;
    }
    bool observe(Take s) noexcept {
        const auto& current=reported_.take;
        if(!s.revision || s.revision<=current.revision || s.request!=current.request ||
           s.source!=current.source || !s.request || !busy(current.state) ||
           !sameTracks(s.pinned,current.pinned)) return false;
        if(s.state==TakeState::saved) {
            if((current.state!=TakeState::stopping && current.state!=TakeState::writing) ||
               !complete(s)) return false;
        } else if(s.state==TakeState::recording) {
            if((current.state!=TakeState::queued && current.state!=TakeState::recording) ||
               s.frames<current.frames) return false;
        } else if(s.state==TakeState::writing) {
            if(current.state!=TakeState::stopping && current.state!=TakeState::writing) return false;
        } else if(s.state!=TakeState::failed && s.state!=TakeState::noFrames) return false;
        if(s.state==TakeState::failed || s.state==TakeState::noFrames) {
            s.frames=0; s.first=0; s.end=0; s.originalMono=false;
            if(s.writer==rec::TakeStatus::published) s.writer=rec::TakeStatus::writeFailed;
        }
        reported_.take=s;
        return true;
    }

    [[nodiscard]] bool folder(const View& shown) noexcept {
        const auto v=project(reported_,true);
        if(!shown.mayChooseFolder || !v.mayChooseFolder ||
           shown.seen.local.revision!=v.seen.local.revision) return false;
        return push(Command{Intent::folder,v.seen.local.source,0,0,{},{},false});
    }
    [[nodiscard]] bool start(const View& shown,rec::Tracks t) noexcept {
        const auto v=project(reported_,true);
        if(!shown.mayRecord || !v.mayRecord || !sameLocal(shown,v) ||
           shown.seen.take.request!=v.seen.take.request || !anyTracks(t) ||
           lastTake_==std::numeric_limits<Id>::max()) return false;
        const auto id=lastTake_+1;
        if(!push({Intent::record,v.seen.local.source,0,id,t,{},false})) return false;
        lastTake_=id;
        reported_.take={0,id,v.seen.local.source,TakeState::queued,t,0,0,0,rec::TakeStatus::capturing,false};
        return true;
    }
    [[nodiscard]] bool stop(const View& shown) noexcept {
        const auto v=project(reported_,true);
        if(!shown.mayStop || !v.mayStop || !sameLocal(shown,v) ||
           shown.seen.take.request!=v.seen.take.request) return false;
        if(!push({Intent::stop,v.seen.local.source,0,v.seen.take.request,{},{},false})) return false;
        reported_.take.state=TakeState::stopping;
        return true;
    }
    [[nodiscard]] bool buses(const View& shown,DualControls requested) noexcept {
        const auto v=project(reported_,true);
        // The panel may still carry the prior Ear button on the same
        // gesture that turns Monitor off. Never block the off action.
        requested.monitorVoice=requested.monitor.enabled && requested.monitorVoice;
        const bool l=!sameBus(requested.monitor,shown.controls.monitor) ||
                     requested.monitorVoice!=shown.controls.monitorVoice;
        const bool e=!sameBus(requested.stream,shown.controls.stream);
        // Existing panel delivers the full snapshot. One gesture may only
        // alter one branch. Reject ambiguous or stale composite writes.
        if(l==e) return false;
        if(l) {
            if(!shown.monitorReady || !v.monitorReady || !sameLocal(shown,v) ||
               !validBus(requested.monitor))
                return false;
            if(!push({Intent::monitor,v.seen.local.source,0,0,{},requested.monitor,requested.monitorVoice}))
                return false;
            reported_.local.monitor=requested.monitor;
            reported_.local.earVoice=requested.monitorVoice;
            return true;
        }
        if(!shown.streamReady || !v.streamReady || !sameLocal(shown,v) ||
           shown.seen.external.revision!=v.seen.external.revision ||
           shown.seen.external.transport.epoch!=v.seen.external.transport.epoch ||
           !validBus(requested.stream)) return false;
        if(!push({Intent::stream,v.seen.local.source,v.seen.external.transport.epoch,0,{},requested.stream,false}))
            return false;
        reported_.external.stream=requested.stream;
        return true;
    }

    [[nodiscard]] std::optional<Command> takeCommand(Intent lane) noexcept {
        const auto i=static_cast<unsigned>(lane);
        if(i>=pending_.size()) return {};
        const auto cmd=std::exchange(pending_[i],{});
        if(!cmd || cmd->source!=reported_.local.source) return {};
        const auto v=project(reported_,true);
        switch(lane) {
            case Intent::folder:
                if(!v.mayChooseFolder) return {};
                break;
            case Intent::monitor:
                if(!v.monitorReady) return {};
                break;
            case Intent::stream:
                if(!v.streamReady || cmd->endpoint!=v.seen.external.transport.epoch) return {};
                break;
            case Intent::record:
                if(cmd->take!=reported_.take.request || !rateReady(reported_.local)) return {};
                if(reported_.take.state==TakeState::stopping) {
                    // Stop posted before the fixture even took Record.
                    reported_.take.state=TakeState::noFrames;
                    reported_.take.writer=rec::TakeStatus::noFrames;
                    return {};
                }
                if(reported_.take.state!=TakeState::queued) return {};
                break;
            case Intent::stop:
                if(cmd->take!=reported_.take.request || !rateReady(reported_.local) ||
                   reported_.take.state!=TakeState::stopping) return {};
                break;
        }
        return cmd;
    }

private:
    static bool sameBus(BusControls a,BusControls b) noexcept {
        return a.enabled==b.enabled && a.mute==b.mute && a.gain==b.gain;
    }
    static bool sameLocal(const View& a,const View& b) noexcept {
        return a.seen.local.revision==b.seen.local.revision && a.seen.local.source==b.seen.local.source;
    }
    bool push(Command c) noexcept {
        auto& item=pending_[static_cast<unsigned>(c.what)];
        if(item) return false;
        item=c;
        return true;
    }
    Observation reported_;
    std::array<std::optional<Command>,5> pending_{};
    Id lastTake_{},latestSource_{},latestExternal_{};
    bool sourceRetired_{},externalRetired_{};
};

// Ordinary construction exposes only a passive projection. The explicit
// experimental constructor below is only available when a fixture target
// chooses that template instantiation, and it needs a second visible opt-in.
template<bool AllowFixture=false>
class Controller final {
public:
    Controller()=default;
    explicit Controller(FixtureOwner& owner,bool enteredExperiment) noexcept requires(AllowFixture)
        : owner_(enteredExperiment?&owner:nullptr) {}
    void observed(Observation now) noexcept { passive_=now; }
    [[nodiscard]] View view() const noexcept { return owner_?project(owner_->view(),true):project(passive_); }
    [[nodiscard]] bool folder(const View& seen) noexcept {return owner_ && owner_->folder(seen);}
    [[nodiscard]] bool record(const View& seen,rec::Tracks tracks) noexcept {
        return owner_ && owner_->start(seen,tracks);
    }
    [[nodiscard]] bool stop(const View& seen) noexcept {return owner_ && owner_->stop(seen);}
    [[nodiscard]] bool mix(const View& seen,DualControls c) noexcept {return owner_ && owner_->buses(seen,c);}
private:
    Observation passive_;
    FixtureOwner* owner_{};
};

} // namespace voxgleam::routing::output_page
