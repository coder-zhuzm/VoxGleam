#pragma once
#include <voxgleam/chain.hpp>
#include <complex>
#include <optional>

namespace voxgleam::rack::four_eq {
using Bands=std::array<dsp::Eq,4>;
constexpr double minHz=40, maxHz=16000, minGain=-3, maxGain=3, minQ=.5, maxQ=3;
constexpr double graphRate=48000, graphMaxDb=12;
constexpr Bands join(const std::array<dsp::Eq,2>& base,const std::array<dsp::Eq,2>& extra) noexcept {
    return {base[0],base[1],extra[0],extra[1]};
}
inline bool valid(const Bands& v) noexcept {
    dsp::Params a,b;
    a.eq={v[0],v[1]}; b.eq={v[2],v[3]};
    return dsp::valid(a) && dsp::valid(b);
}
inline bool isFlat(const Bands& v) noexcept {
    return std::all_of(v.begin(),v.end(),[](auto b){return b.db==0;});
}
inline double frequencyAt(double x) noexcept {
    return minHz*std::pow(maxHz/minHz,std::clamp(x,0.,1.));
}
inline double frequencyUnit(double hz) noexcept {
    return std::log(std::clamp(hz,minHz,maxHz)/minHz)/std::log(maxHz/minHz);
}

// Preview only, not live parameter automation. Uses exactly the production
// peaking coefficient builder but allocates no DSP state in an audio callback.
// The topology contains these four peaks; HPF/compressor/levels are excluded.
class Response final {
public:
    explicit Response(const Bands& bands,unsigned rate=48000) noexcept : rate_(rate) {
        if ((rate!=44100 && rate!=48000) || !valid(bands)) {rate_=0; return;}
        for (const auto& b:bands) if (b.db!=0) peaks_[count_++].peak(b,rate);
    }
    [[nodiscard]] double at(double hz) const noexcept {
        if (!rate_ || !std::isfinite(hz) || hz<=0 || hz>=rate_*.5) return 0;
        const auto z=std::polar(1.,-2*std::numbers::pi*hz/rate_);
        const auto zz=z*z;
        double db=0;
        for (unsigned i=0;i<count_;++i) {
            const auto& p=peaks_[i];
            db+=20*std::log10(std::abs((p.b0+p.b1*z+p.b2*zz)/(1.+p.a1*z+p.a2*zz)));
        }
        return db;
    }
private:
    std::array<dsp::detail::Biquad,4> peaks_{};
    unsigned count_{},rate_{};
};

class Draft final {
public:
    // Follow working Scene changes without losing a local gesture when the
    // owner just re-polls the same values. External scene replacement wins.
    bool sync(Bands scene) noexcept {
        if (!valid(scene) || scene==baseline_) return false;
        baseline_=scene;
        reset();
        return true;
    }
    [[nodiscard]] const Bands& base() const noexcept { return baseline_; }
    [[nodiscard]] const Bands& values() const noexcept { return draft_; }
    [[nodiscard]] bool dirty() const noexcept { return draft_!=baseline_; }
    // A flat preview can conceal an unapplied non-flat draft. Once the
    // user explicitly applies the preview, its optional undo is history.
    [[nodiscard]] bool hasUncommittedEdits() const noexcept {
        return dirty() || (restore_ && unappliedBeforeBypass_);
    }
    [[nodiscard]] bool mayBypass() const noexcept { return restore_.has_value() || !isFlat(draft_); }
    [[nodiscard]] bool locallyBypassed() const noexcept { return restore_.has_value(); }
    bool set(unsigned i,dsp::Eq band) noexcept {
        if (i>=draft_.size()) return false;
        auto candidate=draft_;
        candidate[i]=band;
        if (!valid(candidate) || candidate==draft_) return false;
        draft_=candidate;
        restore_.reset();
        return true;
    }
    bool flipBypass() noexcept {
        if (restore_) {draft_=*restore_; restore_.reset(); return true;}
        if (isFlat(draft_)) return false;
        unappliedBeforeBypass_=dirty();
        restore_=draft_;
        for (auto& band:draft_) band.db=0;
        return true;
    }
    void reset() noexcept { draft_=baseline_; restore_.reset(); }
    // Owner returns success only after stopped Scene transaction accepts the
    // whole patch. No runtime receipt, no live Engine change.
    void committed() noexcept { baseline_=draft_; unappliedBeforeBypass_=false; }
private:
    Bands baseline_{},draft_{};
    std::optional<Bands> restore_;
    bool unappliedBeforeBypass_{};
};
}
