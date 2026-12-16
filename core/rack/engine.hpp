#pragma once
#include "core/rack/gate.hpp"
#include "core/rack/mixer.hpp"
#include "core/rack/route.hpp"
#include <voxgleam/chain.hpp>
#include <array>

namespace voxgleam::rack {
// Core effect graph. Same serialized-owner contract as RouteGate. No OS
// callbacks, allocation, device discovery, stream opening, or UI work here.
class Engine final {
public:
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
            !extraEq_.prepare(rate_,extraEqSettings_) ||
            !effects_.prepare(rate_,effectSettings_) || !mixer_.prepare(rate_)) {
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
    Result process(Id token, Inputs in, Output out, const Controls& controls) noexcept {
        const auto allowed=route_.gateControls(token,controls);
        if (!allowed.armed || allowed.mainMute) {
            Controls requested; requested.armed=true;
            if (audible_ && route_.gateControls(token,requested).armed) {
                audible_=false; mixer_.reset(); gate_.reset(); extraEq_.reset(); effects_.reset();
            }
            // No block from a stale epoch may alter the state of a new route.
            // Clear only safe (non-aliasing) output; do not call the live mixer.
            Mixer silence;
            return silence.process(in,out,{});
        }
        if (out.left.size()!=block_ || in.mic.size()!=block_ || !Mixer::buffersValid(in,out)) {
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
        extraEq_.process(work.data(),work.size());
        effects_.process(work.data(),work.size());
        return mixer_.process({work,in.left,in.right},out,allowed);
    }
private:
    void reset() noexcept { rate_=0; block_=0; audible_=false; mixer_.reset(); gate_.reset(); }
    RouteGate route_;
    Mixer mixer_;
    NoiseGate gate_;
    dsp::Chain extraEq_,effects_;
    GateSettings gateSettings_;
    dsp::Params extraEqSettings_,effectSettings_;
    unsigned rate_{}, block_{};
    bool audible_{};
    std::array<float,Mixer::maxFrames> scratch_{};
};
}
