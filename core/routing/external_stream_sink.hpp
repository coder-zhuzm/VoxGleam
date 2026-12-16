#pragma once
#include "core/rack/async_clock_bridge.hpp"
#include "core/routing/dual_bus.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <span>

namespace voxgleam::routing::software_rate { class OutputAdapter; }

namespace voxgleam::routing::external_sink {

namespace fifo = voxgleam::rack::async_clock;
using Id=fifo::Epoch;
using Time=std::chrono::steady_clock::time_point;

// Only a local render endpoint verified as the explicitly chosen virtual
// line. OBS (if configured independently) may consume it; this owner does not
// enumerate OBS, select its inputs, communicate with it, or use the network.
enum class Platform { unknown, windows, mac, softwareFixture };
struct Target {
    Platform platform{};
    std::array<std::uint8_t,32> nativeId{};
    Id incarnation{},catalogRevision{}; // exact catalog/plug lifetime, not a display name
    unsigned rate{},frames{};
    friend bool operator==(const Target&,const Target&)=default;
};
struct Source {
    Id nativeLease{},tapTopology{}; // existing, independently authorized rack source
    unsigned rate{},frames{};
    friend bool operator==(const Source&,const Source&)=default;
};
struct Watermarks {
    unsigned targetFill{},maxFill{},maxPpm{};
    friend bool operator==(const Watermarks&,const Watermarks&)=default;
};
struct Request {
    Source source;
    Target target;
    Watermarks queue;
    friend bool operator==(const Request&,const Request&)=default;
};
struct SelectionFacts {
    Source source;
    Target target;
    bool sourceReady{},releasedD4{},releasedD5{},preMonitorTapReady{};
    bool targetAvailable{},verifiedLocalVirtualRender{};
};

// Re-read exact facts after native open and before handing off. Scope: two
// writable Float32 planar lanes (or an already-prepared adapter), an actual
// independent clock, and the same nominal rate. This is not a rate converter.
struct OpenFacts {
    SelectionFacts seen;
    Id nativeHandle{};
    bool renderClockIndependent{},nativeClockStampSupported{};
    bool exactStereoFloat32{},preparedPlanarOutput{};
};
struct Review {
    Id challenge{};
    Request visible;
};
struct CloseProof {
    Id epoch{},nativeHandle{};
    Target acquisitionTarget;
    fifo::CloseAck target{fifo::CloseAck::unknown};
    bool noHandleWasCreated{};
    // The producer SUBSCRIPTION to this sink is detached/drained. This is
    // NOT an instruction to stop the real mic, source callback or recording.
    bool sourceTapDetachedAndDrained{},allEventsDrained{};
};
struct SourceBlock {
    Id sinkEpoch{},sourceLease{},tapTopology{};
    fifo::Stamp stamp;
    std::span<const float> postStripVoice, backingLeft,backingRight,wetLeft,wetRight;
};
struct SinkBlock {
    Id sinkEpoch{},nativeHandle{};
    fifo::Stamp stamp;
    fifo::Output output;
};

enum class Fault : unsigned {
    none,userStopped,sourceLost,targetLost,unverifiedOpen,badBuffer,
    badSamples,badClock,queueOverflow,queueUnderflow
};
enum class Feed { ignored,queued,sinkFailed };
enum class Disposition { audio,silence,discard };
struct Delivery {
    Disposition use{Disposition::discard};
    Fault reason{Fault::none};
};
enum class Phase { idle,opening,readyMuted,priming,sending,needsDrain };
enum class TopologyLease { neverAdmitted,held,stoppedAndDrained };
struct View {
    Id epoch{};
    Phase phase{Phase::idle};
    TopologyLease topology{TopologyLease::neverAdmitted};
    Fault reason{Fault::none}; // last reason remains visible after close
    fifo::Metrics queue;      // advisory exact local counts, not sink latency or OBS delivery
    std::uint64_t queueBudgetUs{};
};

// No source teardown or side effect on the recording/local monitor graph.
// Owner methods serialize review/open/service/close. One source callback
// and one distinct render callback may run concurrently while active. Only
// revoke(), feed(), render() and maySubmit() are callback/event safe. No
// caller may recycle this object until both subscription/target sides and
// all native events have discharged the exact epoch's close proof.
class Sink final {
public:
    // Merely issue a UI challenge. Physical requests still require identical
    // nominal rates. There is no native opt-in to the software fixture.
    [[nodiscard]] Review review(const Request& wanted,const SelectionFacts& fresh,Time now) noexcept {
        return reviewImpl(wanted,fresh,now,{});
    }
    [[nodiscard]] Id confirmOpen(const Review& visible,bool userApproved,
                                 const SelectionFacts& fresh,Time now) noexcept {
        if(!visible.challenge || visible.challenge!=review_.challenge) return 0;
        const auto saved=review_; review_={};
        const auto transform=reviewedTransform_; reviewedTransform_={};
        if(bound_ || saved.visible!=visible.visible || !userApproved || now<reviewedAt_ ||
           now-reviewedAt_>std::chrono::seconds(30) || !matches(saved.visible,fresh) ||
           sequence_>=maxEpoch) return 0;
        wanted_=saved.visible;
        transform_=transform;
        bound_=++sequence_;
        handle_=0;
        fifoOwned_=false;
        sent_.store(false,std::memory_order_relaxed);
        gain_.store(100,std::memory_order_relaxed);
        gate_.store(pack(bound_,State::opening),std::memory_order_release);
        return bound_;
    }

    // Owner calls only while BOTH sink callback paths are detached/quiescent,
    // after acquiring the exact authorized endpoint. Early calls to render
    // return zeros/drop; no other output is ever selected.
    [[nodiscard]] bool openedQuiescent(Id id,const OpenFacts& factual) noexcept {
        if(!id || id!=bound_ || fifoOwned_) return false;
        const auto before=state(id);
        if(before!=State::opening && !fault(before)) return false;
        // Keep a late handle reported for this exact acquisition even after
        // cancellation. It must drain, and can never authorize transmission.
        if(handle_ && factual.nativeHandle!=handle_) {
            (void)trip(id,Fault::unverifiedOpen);
            return false;
        }
        if(factual.nativeHandle) handle_=factual.nativeHandle;
        if(before!=State::opening) return false;
        if(!validOpen(factual)) {
            (void)trip(id,Fault::unverifiedOpen);
            return false;
        }
        if(!fifo_.configureQuiescent(id,budget(wanted_,transform_))) {
            (void)trip(id,Fault::unverifiedOpen);
            return false;
        }
        fifoOwned_=true;
        if(!streamOnly_.armQuiescent(id,wanted_.source.rate,wanted_.source.frames,{false,true})) {
            (void)trip(id,Fault::unverifiedOpen);
            return false;
        }
        auto expected=pack(id,State::opening);
        if(gate_.compare_exchange_strong(expected,pack(id,State::prepared),std::memory_order_acq_rel))
            return true;
        // Device event won while opening; owner cannot resurrect this epoch.
        (void)fifo_.reportStop(id);
        (void)streamOnly_.revoke(id);
        return false;
    }
    // A separate visible Send decision, never an automatic side effect of
    // opening, reconnect, catalog refresh, project load, or audio activity.
    [[nodiscard]] bool enable(Id id,bool userApproved,const OpenFacts& fresh) noexcept {
        if(id!=bound_ || state(id)!=State::prepared || !userApproved) return false;
        if(!validOpen(fresh) || fresh.nativeHandle!=handle_) {
            (void)trip(id,Fault::targetLost);
            return false;
        }
        auto expected=pack(id,State::prepared);
        return gate_.compare_exchange_strong(expected,pack(id,State::active),std::memory_order_acq_rel);
    }
    [[nodiscard]] bool setExternalGain(Id id,float linear) noexcept {
        const auto s=state(id);
        if(id!=bound_ || (s!=State::prepared && s!=State::active) ||
           !std::isfinite(linear) || linear<0.f || linear>2.f) return false;
        gain_.store(unsigned(std::lround(linear*100.f)),std::memory_order_release);
        return true;
    }
    // Owner verifies CURRENT identity and source authorization. Changing the
    // observed endpoint or losing proof never leads to catalog-name fallback.
    [[nodiscard]] bool revalidate(Id id,const OpenFacts& fresh) noexcept {
        const auto s=state(id);
        if(id!=bound_ || (s!=State::prepared && s!=State::active)) return false;
        if(!sourceMatches(wanted_,fresh.seen)) {
            (void)trip(id,Fault::sourceLost);
            return false;
        }
        if(!validOpen(fresh) || fresh.nativeHandle!=handle_) {
            (void)trip(id,Fault::targetLost);
            return false;
        }
        return true;
    }

    // Owner stops; approved event callback reports loss of THIS endpoint/
    // subscription with the exact sink epoch. No other source is stopped.
    [[nodiscard]] bool revoke(Id id,Fault cause) noexcept {
        return trip(id,cause==Fault::none?Fault::userStopped:cause);
    }
    [[nodiscard]] bool closeQuiescent(const CloseProof& proof) noexcept {
        const auto s=state(proof.epoch);
        if(!bound_ || bound_!=proof.epoch || !fault(s) ||
           proof.target!=fifo::CloseAck::closedAndDrained || proof.acquisitionTarget!=wanted_.target ||
           !proof.sourceTapDetachedAndDrained || !proof.allEventsDrained) return false;
        if(handle_ ? proof.noHandleWasCreated || proof.nativeHandle!=handle_
                   : !proof.noHandleWasCreated || proof.nativeHandle!=0) return false;
        if(fifoOwned_ && !fifo_.closeQuiescent(bound_,proof.target)) return false;
        lastDrainMetrics_=fifoOwned_?fifo_.metrics():fifo::Metrics{};
        // This proof is about the target acquisition, even if the native open
        // failed before handle publication. Never simulate it on a timer.
        bound_=handle_=0;
        fifoOwned_=false;
        review_={};
        reviewedTransform_={};
        // Keep the retired budget visible, and do not call its transform.
        transform_.apply=nullptr;
        transform_.owner=nullptr;
        return true;
    }

    // Source callback: independent stream-only DSP to private stereo scratch.
    // A malformed stream tap/clock mutes only the external leg. Never pass
    // its status through to the caller as a main Engine/recording failure.
    [[nodiscard]] Feed feed(const SourceBlock& f) noexcept {
        if(state(f.sinkEpoch)!=State::active) return Feed::ignored;
        if (f.sourceLease!=wanted_.source.nativeLease || f.tapTopology!=wanted_.source.tapTopology) {
            (void)trip(f.sinkEpoch,Fault::sourceLost);
            return Feed::sinkFailed;
        }
        const auto n=wanted_.source.frames;
        if(f.postStripVoice.size()!=n) {
            (void)trip(f.sinkEpoch,Fault::badBuffer);
            return Feed::sinkFailed;
        }
        auto l=std::span(left_).first(n),r=std::span(right_).first(n);
        DualControls c{};
        c.stream={true,false,float(gain_.load(std::memory_order_acquire))/100.f};
        const auto rendered=streamOnly_.render(f.sinkEpoch,
            {f.postStripVoice,f.backingLeft,f.backingRight,f.wetLeft,f.wetRight,{}},{{},{l,r}},c);
        if(rendered.status!=Status::ok || !rendered.outputValid) {
            if(state(f.sinkEpoch)!=State::active) return Feed::ignored;
            const auto why=rendered.status==Status::invalidSamples?Fault::badSamples:Fault::badBuffer;
            (void)trip(f.sinkEpoch,why);
            return Feed::sinkFailed;
        }
        // Only the software fixture can present this private transformer.
        // It sees the already limited external copy, never a raw/local stem.
        auto result=fifo::Code::accepted;
        if(transform_.apply) {
            const auto converted=transform_.apply(transform_.owner,f.sinkEpoch,f.stamp,{l,r});
            result=converted.code;
            if(result==fifo::Code::accepted) {
                if(converted.input.left.empty()) return Feed::ignored; // waiting for lookahead/start
                result=fifo_.push(f.sinkEpoch,converted.stamp,converted.input);
            }
        } else {
            result=fifo_.push(f.sinkEpoch,f.stamp,{l,r});
        }
        if(result==fifo::Code::accepted) return Feed::queued;
        if(state(f.sinkEpoch)!=State::active) return Feed::ignored;
        (void)trip(f.sinkEpoch,queueFault(result));
        return Feed::sinkFailed;
    }

    // A completely different clock drives this callback. Physical storage
    // validity is established by the native bridge BEFORE constructing spans.
    [[nodiscard]] Delivery render(const SinkBlock& b) noexcept {
        if(!safe(b.output)) {
            (void)trip(b.sinkEpoch,Fault::badBuffer);
            return {Disposition::discard,Fault::badBuffer};
        }
        const auto zeros=[&](Fault why) noexcept {
            std::ranges::fill(b.output.left,0.f);
            std::ranges::fill(b.output.right,0.f);
            return Delivery{Disposition::silence,why};
        };
        if(state(b.sinkEpoch)!=State::active) return zeros(reason(state(b.sinkEpoch)));
        if(b.nativeHandle!=handle_) {
            (void)trip(b.sinkEpoch,Fault::targetLost);
            return zeros(Fault::targetLost);
        }
        const auto got=fifo_.pull(b.sinkEpoch,b.stamp,b.output);
        if(!got.outputKnown) {
            const auto why=queueFault(got.code);
            (void)trip(b.sinkEpoch,why);
            return {Disposition::discard,why};
        }
        if(got.code==fifo::Code::priming) return {Disposition::silence,Fault::none};
        if(got.code!=fifo::Code::ready) {
            if(state(b.sinkEpoch)!=State::active) return zeros(reason(state(b.sinkEpoch)));
            const auto why=queueFault(got.code);
            (void)trip(b.sinkEpoch,why);
            return zeros(why);
        }
        if(!maySubmit(b.sinkEpoch)) return zeros(reason(state(b.sinkEpoch)));
        sent_.store(true,std::memory_order_relaxed);
        return {Disposition::audio,Fault::none};
    }
    [[nodiscard]] bool maySubmit(Id id) const noexcept {
        // AND the exact native stream's last gate AND the current render
        // result. No previous frame can be re-submitted after failure.
        return state(id)==State::active && fifo_.accepts(id);
    }

    // Non-RT owner builds the UI snapshot. Never label queue fill as an
    // end-to-end latency measurement or correction as measured drift.
    [[nodiscard]] View view() const noexcept {
        const auto s=decode(gate_.load(std::memory_order_acquire));
        auto p=Phase::idle;
        if(bound_) {
            if(s==State::opening) p=Phase::opening;
            else if(s==State::prepared) p=Phase::readyMuted;
            else if(s==State::active) p=sent_.load(std::memory_order_relaxed)?Phase::sending:Phase::priming;
            else p=Phase::needsDrain;
        }
        const auto queue=fifoOwned_?fifo_.metrics():!bound_?lastDrainMetrics_:fifo::Metrics{};
        const auto topo=bound_?TopologyLease::held:
                        sequence_?TopologyLease::stoppedAndDrained:TopologyLease::neverAdmitted;
        return {bound_,p,topo,reason(s),queue,budget(wanted_,transform_).queueBudgetUs()};
    }

private:
    friend class ::voxgleam::routing::software_rate::OutputAdapter;
    struct ConvertedPacket {
        fifo::Code code{fifo::Code::stale};
        fifo::Stamp stamp{};
        fifo::Input input{};
    };
    struct Transform {
        void* owner{};
        unsigned maxPacket{}; // positive only for the fixture's converted producer clock
        ConvertedPacket (*apply)(void*,Id,fifo::Stamp,fifo::Input) noexcept {};
    };
    Review reviewImpl(const Request& wanted,const SelectionFacts& fresh,Time now,
                      Transform transform) noexcept {
        review_={}; reviewedTransform_={}; reviewedAt_={};
        if(bound_ || !valid(wanted,transform) || !matches(wanted,fresh) || !nextReview()) return {};
        review_={reviewSequence_,wanted}; reviewedTransform_=transform; reviewedAt_=now;
        return review_;
    }

    enum class State : Id {
        idle,opening,prepared,active,
        userStopped,sourceLost,targetLost,unverifiedOpen,badBuffer,badSamples,badClock,overflow,underflow
    };
    static constexpr unsigned stateBits=4;
    static constexpr Id stateMask=(Id{1}<<stateBits)-1,maxEpoch=std::numeric_limits<Id>::max()>>stateBits;
    static_assert(std::atomic<Id>::is_always_lock_free && std::atomic<unsigned>::is_always_lock_free &&
                  std::atomic<bool>::is_always_lock_free && Id(State::underflow)<=stateMask);
    static Id pack(Id epoch,State s) noexcept {return (epoch<<stateBits)|Id(s);}
    static State decode(Id w) noexcept {return State(w&stateMask);}
    State state(Id id) const noexcept {
        const auto w=gate_.load(std::memory_order_acquire);
        return id && (w>>stateBits)==id?decode(w):State::idle;
    }
    static bool fault(State s) noexcept {return s>=State::userStopped;}
    static Fault reason(State s) noexcept {
        return fault(s)?Fault(unsigned(s)-unsigned(State::userStopped)+1):Fault::none;
    }
    static State failed(Fault f) noexcept {
        return f>=Fault::userStopped && f<=Fault::queueUnderflow
            ?State(unsigned(f)+unsigned(State::userStopped)-1):State::userStopped;
    }
    bool trip(Id id,Fault why) noexcept {
        if(!id || id>maxEpoch) return false;
        const auto failure=pack(id,failed(why));
        // At most three retries. Only forward stages are allowed; a new or
        // revoked epoch never participates in an old event notification.
        auto expect=gate_.load(std::memory_order_acquire);
        for(unsigned i=0;i!=3;++i) {
            if((expect>>stateBits)!=id || decode(expect)<State::opening || fault(decode(expect)))
                return false;
            if(gate_.compare_exchange_strong(expect,failure,std::memory_order_acq_rel)) {
                (void)fifo_.reportStop(id);
                (void)streamOnly_.revoke(id);
                return true;
            }
        }
        return false;
    }
    Fault queueFault(fifo::Code c) const noexcept {
        // Counterpart may already have triggered FIFO's first failure, while
        // this wrapper's output gate is still racing to record the reason.
        if(c==fifo::Code::stale) c=fifo_.metrics().state; // atomic reads only
        return fromQueue(c);
    }
    static Fault fromQueue(fifo::Code c) noexcept {
        switch(c) {
            case fifo::Code::invalidClock: return Fault::badClock;
            case fifo::Code::overflow: return Fault::queueOverflow;
            case fifo::Code::underflow: return Fault::queueUnderflow;
            case fifo::Code::badSamples: return Fault::badSamples;
            case fifo::Code::badBuffer: return Fault::badBuffer;
            default: return Fault::targetLost;
        }
    }
    static bool valid(const Request& r,const Transform& transform) noexcept {
        const auto size=r.source.frames,period=r.target.frames;
        const auto q=r.queue;
        const auto b=budget(r,transform);
        const bool fixture=transform.owner && transform.apply && transform.maxPacket &&
            transform.maxPacket<=fifo::Bridge::maxPacket && r.target.platform==Platform::softwareFixture &&
            r.source.rate!=r.target.rate && (r.target.rate==44100 || r.target.rate==48000);
        const bool ordinary=!transform.maxPacket && !transform.owner && !transform.apply &&
            (r.target.platform==Platform::windows || r.target.platform==Platform::mac) &&
            r.source.rate==r.target.rate;
        return r.source.nativeLease && r.source.tapTopology &&
            (r.source.rate==44100 || r.source.rate==48000) && (fixture || ordinary) &&
            (size==128 || size==256) && (period==128 || period==256) &&
            r.target.incarnation && r.target.catalogRevision &&
            std::ranges::any_of(r.target.nativeId,[](auto v){return v!=0;}) &&
            q.targetFill>=2*period && q.targetFill<=q.maxFill && q.maxFill<=fifo::Bridge::capacity &&
            q.maxFill-q.targetFill>=std::max(b.captureMax,period) && q.maxPpm>0 && q.maxPpm<=250;
    }
    static fifo::Budget budget(const Request& r,const Transform& transform) noexcept {
        return {transform.maxPacket?r.target.rate:r.source.rate,r.target.rate,
                transform.maxPacket?transform.maxPacket:r.source.frames,r.target.frames,
                r.queue.targetFill,r.queue.maxFill,r.queue.maxPpm};
    }
    static bool sourceMatches(const Request& w,const SelectionFacts& f) noexcept {
        return f.source==w.source && f.sourceReady && f.releasedD4 && f.releasedD5 && f.preMonitorTapReady;
    }
    static bool matches(const Request& w,const SelectionFacts& f) noexcept {
        return sourceMatches(w,f) && f.target==w.target && f.targetAvailable && f.verifiedLocalVirtualRender;
    }
    bool validOpen(const OpenFacts& a) const noexcept {
        return matches(wanted_,a.seen) && a.nativeHandle && a.renderClockIndependent &&
            a.nativeClockStampSupported && a.exactStereoFloat32 && a.preparedPlanarOutput;
    }
    bool nextReview() noexcept {
        if(reviewSequence_==std::numeric_limits<Id>::max()) return false;
        ++reviewSequence_;
        return true;
    }
    static bool safe(fifo::Output o) noexcept {
        const auto n=o.left.size();
        if(n!=o.right.size() || (n!=128 && n!=256)) return false;
        const std::less<const float*> before;
        return !before(o.left.data(),o.right.data()+n) || !before(o.right.data(),o.left.data()+n);
    }

    // These are written only by the serialized owner, before either
    // callback is attached and after both have positively drained.
    Request wanted_{};
    Review review_{};
    Time reviewedAt_{};
    Transform reviewedTransform_{},transform_{};
    Id bound_{},handle_{},sequence_{},reviewSequence_{};
    bool fifoOwned_{};
    fifo::Metrics lastDrainMetrics_{};
    DualBus streamOnly_;
    fifo::Bridge fifo_;
    std::array<float,256> left_{},right_{}; // source callback owned, never passed to target
    std::atomic<Id> gate_{0};
    std::atomic<unsigned> gain_{100};
    std::atomic<bool> sent_{false};
};
} // namespace voxgleam::routing::external_sink
