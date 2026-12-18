#pragma once
// VG-03: one independent state per channel. All calls except valid() are owned
// by a single processing thread; marshal changes to that thread at block edges.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>

namespace voxgleam::dsp {

struct Eq {
    double hz = 1000, q = 1, db = 0;
    bool operator==(const Eq&) const = default;
};
struct Compressor {
    double thresholdDbfs = -18, ratio = 1, attackMs = 15, releaseMs = 100;
    bool operator==(const Compressor&) const = default;
};
struct DeEsser {
    double hz = 6800, maxReductionDb = 0;
    bool operator==(const DeEsser&) const = default;
};
struct Params {
    double hpfHz = 0;                 // 0 = off
    std::array<Eq, 2> eq{};
    Compressor comp{};
    DeEsser deEss{};
    double outputDb = 0;
    bool operator==(const Params&) const = default;
};

[[nodiscard]] inline bool valid(const Params& p) noexcept {
    const auto in = [](double x, double lo, double hi) noexcept {
        return std::isfinite(x) && x >= lo && x <= hi;
    };
    if (p.hpfHz != 0 && !in(p.hpfHz, 45, 110)) return false;
    for (const auto& e : p.eq) {
        if (!(e.hz == 0 && e.db == 0) && !in(e.hz, 40, 16000)) return false;
        if (!in(e.q, .5, 3) || !in(e.db, -3, 3)) return false;
    }
    const auto& c = p.comp;
    return in(c.thresholdDbfs, -60, 0) && in(c.ratio, 1, 3)
        && in(c.attackMs, .1, 200) && in(c.releaseMs, 5, 2000)
        && in(p.deEss.hz, 3500, 11000) && in(p.deEss.maxReductionDb, 0, 4)
        && in(p.outputDb, -24, 6);
}

namespace detail {
inline double trim(double x) noexcept { return std::abs(x) < 1e-25 ? 0. : x; }
inline double lin(double db) noexcept { return std::pow(10., db / 20.); }
inline double step(double ms, double rate) noexcept {
    return -std::expm1(-1000. / (ms * rate));
}
inline float finiteFloat(double x) noexcept {
    constexpr double limit = std::numeric_limits<float>::max();
    return static_cast<float>(std::clamp(x, -limit, limit));
}
inline Params canonical(Params p) noexcept {
    for (auto& e : p.eq) if (e.db == 0) e = {};
    if (p.comp.ratio == 1) p.comp = {};
    if (p.deEss.maxReductionDb == 0) p.deEss = {};
    return p;
}

// Normalized transposed direct form II; coefficients are changed only when
// preparing an idle bank. The peaking and HP sections use bilinear biquads.
struct Biquad {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, s1 = 0, s2 = 0;
    double tick(double x) noexcept {
        const double y = b0 * x + s1;
        s1 = trim(b1 * x - a1 * y + s2);
        s2 = trim(b2 * x - a2 * y);
        return y;
    }
    void clear() noexcept { s1 = s2 = 0; }
    void configure(double b, double c, double d, double a, double e, double f) noexcept {
        b0 = b / a; b1 = c / a; b2 = d / a; a1 = e / a; a2 = f / a;
        clear();
    }
    void highPass(double hz, double rate) noexcept {
        const double w = 2 * std::numbers::pi * hz / rate;
        const double a = std::sin(w) / std::numbers::sqrt2;
        const double c = std::cos(w), b = .5 * (1 + c);
        configure(b, -2*b, b, 1+a, -2*c, 1-a);
    }
    void peak(Eq e, double rate) noexcept {
        const double w = 2 * std::numbers::pi * e.hz / rate;
        const double a = std::sin(w) / (2 * e.q), c = -2 * std::cos(w);
        const double A = lin(e.db * .5);
        configure(1+a*A, c, 1-a*A, 1+a/A, c, 1-a/A);
    }
    void detector(double hz, double rate) noexcept {
        const double w = 2 * std::numbers::pi * hz / rate;
        const double a = std::sin(w) / 2;
        configure(a, 0, -a, 1+a, -2*std::cos(w), 1-a);
    }
};

struct Bank {
    std::array<Biquad, 3> tone{};
    unsigned count = 0;
    double threshold = 1, slope = 0, attack = 1, release = 1, envelope = 0;
    bool deEssOn = false;
    Biquad detector{}, cut{};
    double band = 0, full = 0, attenuation = 0;
    double energyStep = 1, deAttack = 1, deRelease = 1;
    void clear() noexcept {
        for (auto& f : tone) f.clear();
        detector.clear(); cut.clear();
        envelope = band = full = attenuation = 0;
    }
    void prepare(double rate, const Params& p) noexcept {
        clear();
        count = 0;
        if (p.hpfHz != 0) tone[count++].highPass(p.hpfHz, rate);
        for (const auto& e : p.eq) if (e.db != 0) tone[count++].peak(e, rate);
        threshold = lin(p.comp.thresholdDbfs);
        slope = 1. / p.comp.ratio - 1.;
        attack = step(p.comp.attackMs, rate);
        release = step(p.comp.releaseMs, rate);
        deEssOn = p.deEss.maxReductionDb != 0;
        if (deEssOn) {
            detector.detector(p.deEss.hz, rate);
            cut.peak({p.deEss.hz, .8, -p.deEss.maxReductionDb}, rate);
            energyStep = step(3, rate);
            deAttack = step(2, rate);
            deRelease = step(65, rate);
        }
    }
    double tick(double x) noexcept {
        for (unsigned i = 0; i < count; ++i) x = tone[i].tick(x);
        if (slope != 0) {
            // Hard knee, feed-forward, rectified peak envelope. No make-up gain.
            const double a = std::abs(x);
            envelope = trim(envelope + (a > envelope ? attack : release) * (a - envelope));
            if (envelope > threshold) x *= std::pow(envelope / threshold, slope);
        }
        if (deEssOn) {
            // A high band must dominate neighbouring energy. Only interpolate
            // toward a bounded bell cut; do not reduce the entire voice.
            const double d = detector.tick(x);
            band = trim(band + energyStep * (d * d - band));
            full = trim(full + energyStep * (x * x - full));
            const double mix = std::clamp((band - .16 * full) / (.34 * full + 1e-10), 0., 1.);
            attenuation = trim(attenuation + (mix > attenuation ? deAttack : deRelease) * (mix - attenuation));
            x += attenuation * (cut.tick(x) - x);
        }
        return x;
    }
};
} // namespace detail

// Pure comparison of the validated settings that this Chain would use.
// False is not proof that any given excerpt sounds different. Equal settings
// only model the same rate/input and the same initial processing state.
[[nodiscard]] inline bool sameEffectiveSettings(const Params& a,const Params& b) noexcept {
    return valid(a) && valid(b) && detail::canonical(a)==detail::canonical(b);
}

class Chain {
public:
    // Never silently reconfigure on invalid settings. Starts at unity bypass.
    [[nodiscard]] bool prepare(double rate, const Params& p = {}) noexcept {
        if (!std::isfinite(rate) || rate < 44100 || rate > 192000 || !valid(p)) return false;
        rate_ = rate;
        warmSamples_ = static_cast<unsigned>(std::round(rate_ * .030));
        fadeSamples_ = static_cast<unsigned>(std::round(rate_ * .030));
        trimSamples_ = static_cast<unsigned>(std::round(rate_ * .020));
        target_ = detail::canonical(p);
        reset();
        return true;
    }
    // Reset settles immediately on the last accepted target for reproducible
    // offline renders. Do not call it once per block.
    void reset() noexcept {
        current_ = target_;
        current_.outputDb = 0;
        active_ = 0;
        banks_[0].prepare(rate_, current_);
        banks_[1].clear();
        gain_ = gainTarget_ = detail::lin(target_.outputDb);
        rampLeft_ = warmLeft_ = fadeLeft_ = 0;
    }
    [[nodiscard]] bool setParams(const Params& p) noexcept {
        if (!valid(p)) return false;
        const Params next = detail::canonical(p);
        if (target_ == next) return true; // don't disturb detector histories
        if (next.outputDb != target_.outputDb) {
            gainTarget_ = detail::lin(next.outputDb);
            rampLeft_ = gainTarget_ == gain_ ? 0u : trimSamples_;
            gainStep_ = (gainTarget_ - gain_) / trimSamples_;
        }
        target_ = next;
        if (fadeLeft_ == 0) schedule(); // else coalesce requests to the latest
        return true;
    }
    [[nodiscard]] bool transitioning() const noexcept {
        return warmLeft_ != 0 || fadeLeft_ != 0 || rampLeft_ != 0;
    }
    void process(float* data, std::size_t frames) noexcept {
        if (data == nullptr) return;
        for (std::size_t i = 0; i < frames; ++i) {
            if (!std::isfinite(data[i])) {
                banks_[0].clear(); banks_[1].clear();
                data[i] = 0;
                continue;
            }
            const double x = data[i];
            double y = banks_[active_].tick(x);
            if (warmLeft_ != 0) {
                (void) banks_[active_ ^ 1u].tick(x);
                if (--warmLeft_ == 0) fadeLeft_ = fadeSamples_;
            } else if (fadeLeft_ != 0) {
                const double other = banks_[active_ ^ 1u].tick(x);
                const double w = double(fadeSamples_ - fadeLeft_ + 1) / fadeSamples_;
                y += w * (other - y);
                if (--fadeLeft_ == 0) {
                    active_ ^= 1u;
                    current_ = pending_;
                    schedule();
                }
            }
            if (rampLeft_ != 0) {
                gain_ += gainStep_;
                if (--rampLeft_ == 0) gain_ = gainTarget_;
            }
            y *= gain_;
            if (!std::isfinite(y)) {
                banks_[0].clear(); banks_[1].clear();
                data[i] = 0;
            } else data[i] = detail::finiteFloat(y);
        }
    }
private:
    void schedule() noexcept {
        Params next = target_;
        next.outputDb = 0;
        if (next == current_) { warmLeft_ = 0; return; }
        if (warmLeft_ != 0 && next == pending_) return;
        pending_ = next;
        banks_[active_ ^ 1u].prepare(rate_, pending_);
        warmLeft_ = warmSamples_;
    }
    std::array<detail::Bank, 2> banks_{};
    Params target_{}, current_{}, pending_{};
    double rate_ = 48000, gain_ = 1, gainTarget_ = 1, gainStep_ = 0;
    unsigned active_ = 0, warmLeft_ = 0, fadeLeft_ = 0, rampLeft_ = 0;
    unsigned warmSamples_ = 1440, fadeSamples_ = 1440, trimSamples_ = 960;
};

} // namespace voxgleam::dsp
