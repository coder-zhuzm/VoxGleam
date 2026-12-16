#pragma once
#include "core/rack/backing_duck.hpp"
#include "core/rack/gate.hpp"
#include "core/rack/mixer.hpp"
#include "core/rack/route.hpp"
#include "core/rack/sends.hpp"
#include <voxgleam/chain.hpp>
#include <array>

namespace voxgleam::rack {
// Core effect graph. Same serialized-owner contract as RouteGate. No OS
// callbacks, allocation, device discovery, stream opening, or UI work here.
struct SendAmounts { bool enabled{}; float delay{}, room{}; };
class Engine final {
public:
    // The caller owns this preallocated storage until detaching it. Assignment
    // is rejected while a route is opening/live; existing dry sessions work unchanged.
    bool useSends(Sends* storage,SendSettings settings={}) noexcept {
        if (route_.state()==RouteState::opening || route_.state()==RouteState::live) return false;
        sends_=storage; sendConfig_=settings;
        return true;
    }
    bool select(DeviceRoute route) noexcept {
        reset();
        return route_.choose(route);
    }
    Id confirm(DeviceRoute visible, bool monitoringReviewed) noexcept {
        return route_.confirm(visible,monitoringReviewed);
    }
    bool start(Id id, const Observation& observed) noexcept {
        if (!route_.started(id,observed)) { if (route_.state()!=RouteState::live) reset(); return false; }
        rate_=observed.route.rate;
        block_=observed.route.frames;
        if (!gate_.configure(rate_,gateSettings_) ||
            !duck_.configure(rate_,duckSettings_) ||
            !extraEq_.prepare(rate_,extraEqSettings_) ||
            !effects_.prepare(rate_,effectSettings_) || !mixer_.prepare(rate_) ||
            (sends_ && !sends_->prepare(rate_,sendConfig_))) {
            route_.stop(); reset(); return false;
        }
        gate_.reset();
        return true;
    }
    void fault(Id token, RouteFault reason) noexcept {
        route_.deviceFault(token,reason);
        if (route_.state()!=RouteState::live) reset();
    }
    void stop() noexcept { route_.stop(); reset(); }
    RouteState state() const noexcept { return route_.state(); }
    RouteFault faultCode() const noexcept { return route_.fault(); }
    bool configure(GateSettings gate, const dsp::Params& effects,
                   std::array<dsp::Eq,2> additionalBands = {}) noexcept {
        // Never partially commit a bad block of controls.
        dsp::Params extra; extra.eq=additionalBands;
        if (!dsp::valid(effects) || !dsp::valid(extra)) return false;
        NoiseGate check;
        if (!check.configure(rate_?rate_:48000,gate)) return false;
        gateSettings_=gate; effectSettings_=effects; extraEqSettings_=extra;
        if (rate_) {
            if (!extraEq_.setParams(extra) || !effects_.setParams(effects)) return false;
            if (!gate_.configure(rate_,gate)) return false;
        }
        return true;
    }
    bool configureBackingDuck(BackingDuckSettings settings) noexcept {
        if (!BackingDuck::valid(settings) || (rate_ && !duck_.configure(rate_,settings))) return false;
        duckSettings_=settings;
        return true;
    }
    Result process(Id token, Inputs in, Output out, const Controls& controls, SendAmounts amounts={}) noexcept {
        const auto allowed=route_.gateControls(token,controls);
        if (!allowed.armed || allowed.mainMute) {
            Controls requested; requested.armed=true;
            if (audible_ && route_.gateControls(token,requested).armed) {
                audible_=false; mixer_.reset(); gate_.reset(); duck_.reset(); extraEq_.reset(); effects_.reset();
                if (sends_) sends_->stop();
            }
            // No block from a stale epoch may alter the state of a new route.
            // Clear only safe (non-aliasing) output; do not call the live mixer.
            Mixer silence;
            return silence.process(in,out,{});
        }
        if (out.left.size()!=block_ || in.mic.size()!=block_ || !in.wetLeft.empty() || !in.wetRight.empty() || !Mixer::buffersValid(in,out)) {
            route_.deviceFault(token,RouteFault::changed);
            reset();
            Mixer silence;
            auto result=silence.process(in,out,{});
            result.status=Status::invalidBuffers;
            return result;
        }
        audible_=true;
        auto work=std::span(scratch_).first(block_);
        std::transform(in.mic.begin(),in.mic.end(),work.begin(),[](float v) {
            return std::isfinite(v)?std::clamp(v,-8.f,8.f):0.f;
        });
        gate_.process(work);
        // Mic audibility and stereo transport are independent. Remove stale
        // duck envelopes on removal and do not re-detect a mute/soloed mic.
        auto backingL=in.left, backingR=in.right;
        if (duck_.needsProcessing() && !backingL.empty()) {
            auto l=std::span(ducked_[0]).first(block_), r=std::span(ducked_[1]).first(block_);
            const bool micAudible=!allowed.mic.mute && (allowed.mic.solo || !allowed.backing.solo);
            duck_.apply(work,backingL,backingR,l,r,micAudible?allowed.mic.gain:0.f);
            backingL=l; backingR=r;
        } else duck_.reset();
        extraEq_.process(work.data(),work.size());
        effects_.process(work.data(),work.size());
        if (!sends_) return mixer_.process({work,backingL,backingR},out,allowed);
        auto delayL=std::span(wet_[0]).first(block_), delayR=std::span(wet_[1]).first(block_);
        auto roomL=std::span(wet_[2]).first(block_), roomR=std::span(wet_[3]).first(block_);
        SendLevels info;
        // A muted/non-solo mic never feeds effects or leaves an old tail.
        const bool sendOpen = amounts.enabled && !allowed.mic.mute &&
                              (allowed.mic.solo || !allowed.backing.solo);
        if (!sends_->process(work,delayL,delayR,roomL,roomR,sendOpen,amounts.delay,amounts.room,info)) {
            route_.deviceFault(token,RouteFault::changed);
            reset();
            Mixer silence;
            silence.process(in,out,{});
            return {Status::invalidControls,{}};
        }
        for (std::size_t i=0;i<block_;++i) { delayL[i]+=roomL[i]; delayR[i]+=roomR[i]; }
        return mixer_.process({work,backingL,backingR,delayL,delayR},out,allowed);
    }
private:
    void reset() noexcept { rate_=0; block_=0; audible_=false; mixer_.reset(); gate_.reset(); duck_.reset(); if (sends_) sends_->stop(); }
    RouteGate route_;
    Mixer mixer_;
    NoiseGate gate_;
    BackingDuck duck_;
    BackingDuckSettings duckSettings_;
    dsp::Chain extraEq_,effects_;
    GateSettings gateSettings_;
    dsp::Params extraEqSettings_,effectSettings_;
    unsigned rate_{}, block_{};
    bool audible_{};
    std::array<float,Mixer::maxFrames> scratch_{};
    std::array<std::array<float,Mixer::maxFrames>,4> wet_{};
    std::array<std::array<float,Mixer::maxFrames>,2> ducked_{};
    Sends* sends_{};
    SendSettings sendConfig_;
};
}
