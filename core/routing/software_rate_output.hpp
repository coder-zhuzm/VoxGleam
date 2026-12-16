#pragma once
#include "core/routing/external_rational_rate.hpp"
#include "core/routing/independent_output.hpp"
#include <array>

namespace voxgleam::routing::software_rate {

using external_sink::CloseProof;
using external_sink::Delivery;
using external_sink::Fault;
using external_sink::Feed;
using external_sink::OpenFacts;
using external_sink::Request;
using external_sink::SelectionFacts;
using external_sink::SinkBlock;
using external_sink::Time;

// Rate-changing access is deliberately limited to the synthetic laboratory.
// "First converted" is the origin of the TRANSFORMED SOURCE clock, never the
// target renderer's timestamp. The source owner supplies a scheduled origin
// at an actual block boundary; it cannot seek or silently choose a new one.
struct Intent {
    Request visible;
    std::uint64_t firstSource{},firstConverted{};
    friend bool operator==(const Intent&,const Intent&)=default;
};
struct Review {
    external_sink::Review challenge;
    Intent visible;
};
struct VerifiedSourceBlock {
    TimedRackBlock timed;
    // Supplied by the synthetic primary owner. It cannot be inferred from
    // the target's rate or from positions on two unrelated clocks.
    unsigned sourceNominalRate{};
};
struct View {
    external_sink::View sink;
    external_rate::Counters conversion;
};

// This class acquires NO real endpoint. A software owner serializes review,
// open, Send, revalidation and close, and uses a typed softwareFixture target.
// Attach its immutable subscription only after openedQuiescent and only to the
// validated software source and fake target callback. Read-only primary
// ticks can continue while attaching/detaching (give them an empty ticket).
// Detach this subscription and the target; join callbacks/events before
// closeQuiescent or destruction. Same queue/DSP/trust gates as ordinary Sink,
// without widening its public native review. No filesystem or heap use here.
class OutputAdapter final {
public:
    explicit OutputAdapter(TakeGraph& local) noexcept : local_(local) {}

    [[nodiscard]] Review review(const Intent& desired,const SelectionFacts& fresh,Time now) noexcept {
        pending_={};
        const auto& w=desired.visible;
        if(!local_.canSubmit(w.source.nativeLease) ||
           !external_rate::Converter::supports(w.source.rate,w.target.rate) ||
           w.target.platform!=external_sink::Platform::softwareFixture) return {};
        const auto challenge=sink_.reviewImpl(w,fresh,now,
            {this,external_rate::Converter::maxOutput,&convertSource});
        if(!challenge.challenge) return {};
        return pending_={challenge,desired};
    }
    [[nodiscard]] ExternalSubscription confirm(const Review& visible,bool approved,
                                               const SelectionFacts& fresh,Time now) noexcept {
        if(!pending_.challenge.challenge ||
           visible.challenge.challenge!=pending_.challenge.challenge) return {};
        const auto saved=pending_; pending_={};
        // A same-challenge alteration consumes the software approval. The
        // saved rate pair and both origins are the ones visibly approved.
        const bool exact=visible.visible==saved.visible &&
                         visible.challenge.visible==saved.challenge.visible;
        const auto& origin=saved.visible;
        const auto id=sink_.confirmOpen(saved.challenge,
             approved && exact && local_.canSubmit(origin.visible.source.nativeLease),fresh,now);
        if(!id) return {};
        const auto& source=origin.visible.source;
        ticket_={source.nativeLease,id,source.tapTopology};
        plan_={id,source.rate,origin.visible.target.rate,origin.firstSource,origin.firstConverted};
        return ticket_;
    }

    [[nodiscard]] bool openedQuiescent(ExternalSubscription t,const OpenFacts& fresh) noexcept {
        if(!matches(t) || converterOwned_) return false;
        if(!local_.canSubmit(t.sourceEpoch)) (void)revoke(t.sinkEpoch,Fault::sourceLost);
        if(!(converterOwned_=converter_.prepareQuiescent(plan_)))
            (void)sink_.revoke(t.sinkEpoch,Fault::unverifiedOpen);
        // Always hand off the exact handle, even after a concurrent revoke.
        // Only the Sink's actual close proof can retire a late acquisition.
        const bool opened=sink_.openedQuiescent(t.sinkEpoch,fresh);
        if(!opened) (void)converter_.revoke(t.sinkEpoch);
        return opened;
    }
    [[nodiscard]] bool enable(ExternalSubscription t,bool approved,const OpenFacts& fresh) noexcept {
        if(!matches(t) || !approved) return false;
        if(!local_.canSubmit(t.sourceEpoch)) {
            (void)revoke(t.sinkEpoch,Fault::sourceLost);
            return false;
        }
        return converter_.maySubmit(t.sinkEpoch) && sink_.enable(t.sinkEpoch,true,fresh);
    }
    [[nodiscard]] bool setGain(ExternalSubscription t,float gain) noexcept {
        return matches(t) && sink_.setExternalGain(t.sinkEpoch,gain);
    }
    [[nodiscard]] bool revalidate(ExternalSubscription t,const OpenFacts& fresh) noexcept {
        if(!matches(t)) return false;
        if(!local_.canSubmit(t.sourceEpoch)) {
            (void)revoke(t.sinkEpoch,Fault::sourceLost);
            return false;
        }
        const bool trusted=sink_.revalidate(t.sinkEpoch,fresh);
        if(!trusted) (void)converter_.revoke(t.sinkEpoch);
        return trusted;
    }

    // Callback/event safe and only for the exact synthetic stream epoch.
    // Deliberately DO NOT flush on live Stop/loss: FIR lookahead and queued
    // audio are suppressed, rather than replayed after the send gate closes.
    [[nodiscard]] bool revoke(external_sink::Id id,Fault why=Fault::userStopped) noexcept {
        const bool won=sink_.revoke(id,why);
        (void)converter_.revoke(id);
        return won;
    }
    [[nodiscard]] bool closeQuiescent(const CloseProof& proof) noexcept {
        if(!sink_.closeQuiescent(proof)) return false;
        // A successful Sink proof includes producer subscription, target
        // and all events. Converter epoch is exactly the same if allocated.
        (void)converter_.revoke(proof.epoch);
        if(converterOwned_ && !converter_.closeQuiescent(proof.epoch,true)) return false;
        converterOwned_=false;
        ticket_={};
        return true;
    }
    [[nodiscard]] View view() const noexcept {return {sink_.view(),converter_.counters()};}

    [[nodiscard]] FanoutResult renderSource(const VerifiedSourceBlock& observed,DualOutputs localOutput,
                                           const DualControls& controls,
                                           ExternalSubscription t={}) noexcept {
        const auto& b=observed.timed;
        const auto id=b.sourceEpoch;
        const bool timed=b.stamp.known && !b.stamp.discontinuity &&
                         b.stamp.firstFrame==b.source.firstFrame;
        if(!timed) (void)local_.revoke(id);
        const auto used=local_.render(id,b.source,localOutput,controls);
        if(!matches(t) || t.sourceEpoch!=id) return {used};
        if(!used.usable() || !local_.canSubmit(id)) {
            (void)revoke(t.sinkEpoch,Fault::sourceLost);
            return {used};
        }
        if(observed.sourceNominalRate!=plan_.sourceRate)
            return {used,revoke(t.sinkEpoch,Fault::sourceLost)?Feed::sinkFailed:Feed::ignored};
        // Prior complete source callbacks don't start the FIR. Crossing
        // the exact anchor or missing it is not a permit to retime samples.
        if(b.stamp.firstFrame<plan_.firstSource &&
           plan_.firstSource-b.stamp.firstFrame>=b.source.frames &&
           b.tapTopology==t.tapTopology) return {used};
        const auto& taps=b.source.taps;
        const auto fed=sink_.feed({t.sinkEpoch,id,b.tapTopology,b.stamp,taps.voice,
                                  taps.backingLeft,taps.backingRight,taps.wetLeft,taps.wetRight});
        if(fed==Feed::sinkFailed) (void)converter_.revoke(t.sinkEpoch);
        return {used,fed};
    }
    [[nodiscard]] Delivery renderTarget(ExternalSubscription t,SinkBlock b) noexcept {
        if(!matches(t) || t.sinkEpoch!=b.sinkEpoch) return silence(b);
        if(!local_.canSubmit(t.sourceEpoch)) (void)revoke(t.sinkEpoch,Fault::sourceLost);
        const auto got=sink_.render(b);
        if(got.reason!=Fault::none) (void)converter_.revoke(t.sinkEpoch);
        if(got.use==external_sink::Disposition::audio && !maySubmit(t)) return silence(b);
        return got;
    }
    // The fake target checks it again at its actual submission boundary.
    // Revocation cannot erase an already handed-off device block.
    [[nodiscard]] bool maySubmit(ExternalSubscription t) const noexcept {
        return matches(t) && local_.canSubmit(t.sourceEpoch) &&
               converter_.maySubmit(t.sinkEpoch) && sink_.maySubmit(t.sinkEpoch);
    }

private:
    [[nodiscard]] bool matches(ExternalSubscription t) const noexcept {
        return t && t.sinkEpoch==ticket_.sinkEpoch && t.sourceEpoch==ticket_.sourceEpoch &&
               t.tapTopology==ticket_.tapTopology;
    }
    Delivery silence(SinkBlock b) noexcept {
        b.sinkEpoch=0; // stale Sink path checks shape/alias before clearing
        return sink_.render(b);
    }
    static external_sink::Sink::ConvertedPacket convertSource(void* owner,external_sink::Id id,
                                external_sink::fifo::Stamp stamp,external_sink::fifo::Input in) noexcept {
        namespace fifo=external_sink::fifo;
        auto& self=*static_cast<OutputAdapter*>(owner);
        const auto p=self.converter_.push(id,{stamp.firstFrame,stamp.known,stamp.discontinuity},
            {in.left,in.right},{self.left_,self.right_});
        if(p.ready() && self.converter_.maySubmit(id))
            return {fifo::Code::accepted,{p.first,true,false},
                    {std::span(self.left_).first(p.frames),std::span(self.right_).first(p.frames)}};
        if(p.status==external_rate::Status::held && self.converter_.maySubmit(id))
            return {fifo::Code::accepted};
        using enum external_rate::State;
        switch(p.state) {
            case badTimeline: case range: return {fifo::Code::invalidClock};
            case badShape: case noSpace: return {fifo::Code::badBuffer};
            case badSample: return {fifo::Code::badSamples};
            default: return {fifo::Code::stale};
        }
    }
    TakeGraph& local_;
    external_sink::Sink sink_;
    external_rate::Converter converter_;
    bool converterOwned_{}; // owner only
    Review pending_;
    ExternalSubscription ticket_; // publish to callbacks only after attach; retire after join
    external_rate::Plan plan_;
    std::array<float,external_rate::Converter::maxOutput> left_{},right_{}; // source only
};

} // namespace voxgleam::routing::software_rate
