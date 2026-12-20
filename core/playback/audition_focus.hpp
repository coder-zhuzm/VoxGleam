#pragma once

#include "../use_case/types.hpp"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <stop_token>
#include <vector>

namespace voxgleam::playback {

// This is a local measurement of an already aligned anonymous pair, not
// a score of how different a person will hear them or which take is better.
struct AuditionFocus {
    app::SampleRange range;          // Relative to the two given spans.
    double windowResidualDb;         // Energy ratio, after fitting one positive gain.
    double excerptResidualDb;        // Same measurement over all jointly active blocks.
    double activeFraction;           // Fraction of the selected frames jointly active.
};

namespace focus_detail {
struct Moment {
    double xx{},xy{},yy{};
    Moment& operator+=(const Moment& next) noexcept {
        xx+=next.xx; xy+=next.xy; yy+=next.yy; return *this;
    }
};
struct Block {
    Moment moment;
    std::size_t frames{};
    std::uint16_t supported{};
    bool active{};
};

inline double fraction(Moment a) noexcept {
    if (a.xx<=0 || a.yy<=0) return 0.;
    if (a.xy<=0) return 1.; // A positive gain cannot compensate opposite polarity.
    const auto rho=a.xy/std::sqrt(a.xx*a.yy);
    // Clamp tiny cancellation/rounding near 1 before taking the logarithm.
    return std::clamp(1.-rho*rho,0.,1.);
}
} // namespace focus_detail

// Work off the audio callback and away from interactive event processing.
// Linear scan over at most 180 s of mono audio (the offline selection cap).
// 50 ms blocks, starts every 250 ms plus the exact final legal start; no copies or writes to audio. Requires
// both clips active on at least 80% of the candidate window. Block activity
// is signal support, not voicing: each track needs adequate RMS and both
// must exceed the absolute amplitude floor on at least 10% of its frames.
// This rejects bursts carried by a handful of clicks. The -40 dB
// absolute and +3 dB concentration gates are conservative objective filters,
// not tested thresholds of audibility. A uniform change yields no suggestion.
[[nodiscard]] inline std::optional<AuditionFocus> suggestAuditionFocus(
        std::span<const float> a,std::span<const float> b,unsigned rate,
        unsigned windowSeconds=3,std::stop_token stop={}) {
    constexpr unsigned blocksPerSecond=20,stepBlocks=5;
    constexpr double minPower=3.162277660168379e-6; // -55 dBFS RMS
    constexpr double relativePower=.003162277660168379; // 25 dB below each clip's peak-block RMS
    constexpr double minResidual=.0001; // -40 dB relative residual energy
    constexpr double minConcentration=1.9952623149688795; // +3 dB
    if ((rate!=44100 && rate!=48000) || windowSeconds<2 || windowSeconds>4 ||
        a.size()!=b.size() || a.size()>std::size_t(rate)*app::maxSelectionSeconds ||
        a.size()<std::size_t(rate)*windowSeconds || stop.stop_requested()) return {};
    const std::size_t step=rate/blocksPerSecond;
    const std::size_t windowBlocks=windowSeconds*blocksPerSecond;
    std::vector<focus_detail::Block> blocks;
    blocks.reserve((a.size()+step-1)/step);
    double peakX=0.,peakY=0.;
    for (std::size_t base=0;base<a.size();base+=step) {
        if (stop.stop_requested()) return {};
        focus_detail::Block block;
        block.frames=std::min(step,a.size()-base);
        for (std::size_t i=0;i<block.frames;++i) {
            const double x=a[base+i],y=b[base+i];
            // Blind playback is finite and peak-safe; do not rank invalid data.
            if (!std::isfinite(x) || !std::isfinite(y) || std::abs(x)>1. || std::abs(y)>1.) return {};
            const auto xx=x*x,yy=y*y;
            block.moment.xx+=xx; block.moment.xy+=x*y; block.moment.yy+=yy;
            block.supported+=(xx>=minPower && yy>=minPower);
        }
        const auto n=static_cast<double>(block.frames);
        peakX=std::max(peakX,block.moment.xx/n);
        peakY=std::max(peakY,block.moment.yy/n);
        blocks.push_back(block);
    }
    const auto gateX=std::max(minPower,peakX*relativePower);
    const auto gateY=std::max(minPower,peakY*relativePower);
    focus_detail::Moment full;
    for (auto& block:blocks) {
        const auto n=static_cast<double>(block.frames);
        block.active=10*block.supported>=block.frames &&
                     block.moment.xx>=gateX*n && block.moment.yy>=gateY*n;
        if (block.active) full+=block.moment;
    }
    const auto global=focus_detail::fraction(full);
    if (global<=0) return {};
    const std::size_t windowFrames=windowBlocks*step;
    double best=0.;
    std::size_t bestAt=0,bestActive=0;
    const auto consider=[&](std::size_t at) {
        focus_detail::Moment local;
        std::size_t active=0;
        const auto end=at+windowFrames;
        for (auto pos=at;pos<end;) {
            const auto index=pos/step, base=index*step;
            const auto& block=blocks[index];
            const auto limit=std::min(end,base+block.frames);
            if (pos==base && limit==base+block.frames) {
                if (block.active) { local+=block.moment; active+=block.frames; }
            } else {
                // Only the exact final start can split a cached block.
                // Count actual contributing frames, never invent silent padding.
                focus_detail::Moment part;
                std::size_t support=0;
                for (auto i=pos;i<limit;++i) {
                    const double x=a[i], y=b[i], xx=x*x, yy=y*y;
                    part.xx+=xx; part.xy+=x*y; part.yy+=yy;
                    support+=(xx>=minPower && yy>=minPower);
                }
                const auto frames=limit-pos;
                if (10*support>=frames && part.xx>=gateX*frames && part.yy>=gateY*frames) {
                    local+=part; active+=frames;
                }
            }
            pos=limit;
        }
        if (5*active<4*windowFrames) return;
        const auto value=focus_detail::fraction(local);
        // Keep earliest start if two candidate values differ only by rounding.
        if (value>=minResidual && value>=global*minConcentration && value>best+1.e-12) {
            best=value; bestAt=at; bestActive=active;
        }
    };
    const auto last=a.size()-windowFrames, stride=stepBlocks*step;
    for (std::size_t at=0;at<=last;at+=stride) {
        if (stop.stop_requested()) return {};
        consider(at);
    }
    if (last%stride && !stop.stop_requested()) consider(last);
    if (best==0 || stop.stop_requested()) return {};
    return AuditionFocus{{bestAt,windowFrames},10.*std::log10(best),10.*std::log10(global),
                         static_cast<double>(bestActive)/static_cast<double>(windowFrames)};
}
} // namespace voxgleam::playback
