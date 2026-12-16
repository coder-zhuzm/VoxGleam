#pragma once
#include <algorithm>
#include <cmath>
#include <span>

namespace voxgleam::rack {

struct BackingDuckSettings {
    bool enabled{};
    float thresholdDbfs{-30.0f};
    float reductionDb{8.0f};
    float attackMs{10.0f};
    float holdMs{80.0f};
    float releaseMs{180.0f};
};

// Serialized audio owner; validated parameters are converted between blocks.
// The detector observes the gated mic, never the backing or a wet return.
class BackingDuck final {
public:
    static bool valid(BackingDuckSettings s) noexcept {
        const auto in=[](float v,float lo,float hi) {
            return std::isfinite(v) && v>=lo && v<=hi;
        };
        return in(s.thresholdDbfs,-72,-6) && in(s.reductionDb,0,24) &&
            in(s.attackMs,.25f,100) && in(s.holdMs,0,500) && in(s.releaseMs,3,1000);
    }

    bool configure(unsigned rate, BackingDuckSettings s) noexcept {
        if ((rate!=44100 && rate!=48000) || !valid(s)) return false;
        const auto samples=[rate](float ms) { return static_cast<unsigned>(std::lround(ms*.001f*rate)); };
        active_=s.enabled && s.reductionDb>0;
        threshold_=std::pow(10.f,s.thresholdDbfs/20.f);
        floor_=std::pow(10.f,-s.reductionDb/20.f);
        holdLength_=samples(s.holdMs);
        attackStep_=(1.f-floor_)/static_cast<float>(std::max(1U,samples(s.attackMs)));
        releaseStep_=(1.f-floor_)/static_cast<float>(std::max(1U,samples(s.releaseMs)));
        if (rate_!=rate) reset();
        rate_=rate;
        remaining_=active_?std::min(remaining_,holdLength_):0;
        bypassStep_=1.f/std::max(1.f,.010f*static_cast<float>(rate_));
        return true;
    }

    void reset() noexcept { remaining_=0; gain_=1.f; }
    bool needsProcessing() const noexcept { return active_ || gain_<1.f; }

    // All spans have the same length; the Engine checked the borrowed
    // inputs and supplies independent, fixed-size destination spans.
    void apply(std::span<const float> mic, std::span<const float> left, std::span<const float> right,
               std::span<float> outL,std::span<float> outR,float detectorGain) noexcept {
        const bool detector=active_ && std::isfinite(detectorGain) && detectorGain>0 && detectorGain<=2.f;
        if (!detector) remaining_=0; // Mute/solo must never extend a hold.
        for (std::size_t i=0;i<mic.size();++i) {
            const bool hit=detector && std::abs(mic[i])*detectorGain>=threshold_;
            const bool duck=hit || remaining_>0;
            if (hit) remaining_=holdLength_;
            else if (remaining_) --remaining_;
            if (duck && gain_>floor_) gain_=std::max(floor_,gain_-attackStep_);
            else if (duck && gain_<floor_) gain_=std::min(floor_,gain_+std::max(releaseStep_,bypassStep_));
            else if (!duck) gain_=std::min(1.f,gain_+(active_?releaseStep_:bypassStep_));
            // Match Mixer sanitization before attenuation, even above +/-8.
            outL[i]=sample(left[i])*gain_;
            outR[i]=sample(right[i])*gain_;
        }
    }
private:
    static float sample(float x) noexcept {return std::isfinite(x)?std::clamp(x,-8.f,8.f):0.f;}
    unsigned rate_{},holdLength_{},remaining_{};
    bool active_{};
    float threshold_{1.f},floor_{1.f},attackStep_{},releaseStep_{},bypassStep_{},gain_{1.f};
};

}
