#pragma once
#include <algorithm>
#include <cmath>
#include <span>

namespace voxgleam::rack {
struct GateSettings {
    bool enabled{};
    float thresholdDb{-42.0f}, rangeDb{18.0f}, attackMs{4.0f}, holdMs{70.0f}, releaseMs{95.0f};
    bool operator==(const GateSettings&) const noexcept = default;
};

// One mono instance, one audio owner. Configuration is committed between
// blocks. Precompute all time/level conversions outside the sample loop.
class NoiseGate final {
public:
    bool configure(unsigned rate, GateSettings s) noexcept {
        const auto in = [](float v,float lo,float hi) { return std::isfinite(v) && v >= lo && v <= hi; };
        if ((rate!=44100 && rate!=48000) || !in(s.thresholdDb,-72,-6) || !in(s.rangeDb,0,60) ||
            !in(s.attackMs,.25f,50) || !in(s.holdMs,0,600) || !in(s.releaseMs,3,1000)) return false;
        const auto samples = [rate](float ms) { return static_cast<unsigned>(std::lround(ms*.001f*rate)); };
        const auto amp = [](float db) { return std::pow(10.f,db/20.f); };
        enabled_=s.enabled && s.rangeDb > 0.f;
        high_=amp(s.thresholdDb);
        low_=amp(s.thresholdDb-3.f);
        floor_=amp(-s.rangeDb);
        holdFrames_=samples(s.holdMs);
        attackStep_=(1.f-floor_)/std::max(1U,samples(s.attackMs));
        releaseStep_=(1.f-floor_)/std::max(1U,samples(s.releaseMs));
        if (rate_!=rate) { rate_=rate; reset(); }
        // Don't lengthen an in-flight hold when reducing its configured time.
        hold_=std::min(hold_,holdFrames_);
        return true;
    }
    void reset() noexcept {
        open_=false; hold_=0; gain_=enabled_?floor_:1.f;
    }
    void process(std::span<float> buffer) noexcept {
        if (!rate_) { std::fill(buffer.begin(),buffer.end(),0.f); return; }
        for (auto& sample:buffer) {
            if (!std::isfinite(sample)) sample=0;
            if (!enabled_) {
                // Click-controlled exit from the last gain; then bit-exact finite bypass.
                open_=false; hold_=0;
                gain_=std::min(1.f,gain_+1.f/static_cast<float>(std::max(1U,rate_/200)));
                if (gain_!=1.f) sample*=gain_;
                continue;
            }
            const float absolute=std::abs(sample);
            if (absolute>=high_ || (open_ && absolute>=low_)) {
                open_=true; hold_=holdFrames_;
            } else if (hold_) {
                --hold_;
            } else open_=false;
            const auto target=open_?1.f:floor_;
            const auto step=target>gain_?attackStep_:releaseStep_;
            gain_=std::clamp(gain_+std::clamp(target-gain_,-step,step),0.f,1.f);
            sample*=gain_;
        }
    }
    float linearGain() const noexcept { return gain_; }
private:
    unsigned rate_{}, hold_{}, holdFrames_{};
    bool enabled_{}, open_{};
    float high_{1},low_{1},floor_{1},attackStep_{},releaseStep_{},gain_{1};
};
}
