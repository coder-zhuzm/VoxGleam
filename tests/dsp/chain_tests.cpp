#include <voxgleam/chain.hpp>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <numbers>
#include <random>
#include <vector>

namespace {
using namespace voxgleam::dsp;
using Audio = std::vector<float>;
#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); std::exit(1); } } while (false)

double db(double amplitude) { return 20 * std::log10(amplitude); }
double amplitude(double level) { return std::pow(10., level / 20); }

double rms(const Audio& x, std::size_t skip = 0) {
    double sum = 0.;
    for (auto i = skip; i < x.size(); ++i) sum += double(x[i]) * x[i];
    return std::sqrt(sum / (x.size() - skip));
}

Audio sine(std::size_t rate, double hz) {
    Audio x(rate);
    for (std::size_t i = 0; i < x.size(); ++i)
        x[i] = static_cast<float>(.2 * std::sin(2. * std::numbers::pi * hz * i / rate));
    return x;
}

double sineGain(unsigned rate, Params p, double hz) {
    auto x = sine(rate, hz);
    const auto reference = rms(x, rate/2);
    Chain c; CHECK(c.prepare(rate, p)); c.process(x.data(), x.size());
    return db(rms(x, rate/2) / reference);
}

Params fullChain() {
    Params p;
    p.hpfHz = 75;
    p.eq = {Eq{280., 1., -2.5}, Eq{3050., 1.3, 2.25}};
    p.comp = {-20., 2., 10., 100.};
    p.deEss = {6800., 3.};
    p.outputDb = -1.5;
    return p;
}

void validation() {
    Chain c;
    CHECK(valid(Params{}));
    auto bad = fullChain();
    bad.hpfHz = 44.999;
    CHECK(!valid(bad) && !c.prepare(44100, bad));
    bad = {}; bad.comp.attackMs = std::numeric_limits<double>::quiet_NaN(); CHECK(!valid(bad));
    bad = {}; bad.comp.ratio = 3.01; CHECK(!valid(bad));
    bad = {}; bad.eq[1].db = 3.1; CHECK(!valid(bad));
    bad = {}; bad.eq[1].q = .41; CHECK(!valid(bad));
    bad = {}; bad.deEss.maxReductionDb = 4.01; CHECK(!valid(bad));
    bad = {}; bad.outputDb = std::numeric_limits<double>::infinity(); CHECK(!valid(bad));
    CHECK(!c.prepare(std::numeric_limits<double>::quiet_NaN()));
    CHECK(!c.prepare(0)); CHECK(!c.prepare(8000)); CHECK(!c.prepare(384000));
    Params limits{110, {Eq{40.,.5,-3.}, Eq{16000.,3.,3.}}, {-60.,3.,.1,2000.}, {11000.,4.},6.};
    CHECK(valid(limits));
    CHECK(c.prepare(44100, limits));
    CHECK(!c.setParams(bad));
    CHECK(!c.transitioning());
    auto x = sine(44100, 2000), y = x;
    Chain ref; CHECK(ref.prepare(44100, limits));
    c.process(x.data(), x.size()); ref.process(y.data(), y.size());
    CHECK(x == y);
}

void identityAndBlocks(unsigned rate) {
    Chain c, left, right;
    std::mt19937 rng(4097);
    Audio raw(rate + 13);
    for (float& v : raw) v = float(double(rng()) / std::mt19937::max() - .5);
    raw[0] = -0.f;
    raw[1] = 1.0f;
    raw[2] = -1.0f;
    raw[3] = std::numeric_limits<float>::denorm_min();
    CHECK(c.prepare(rate));
    auto x = raw;
    c.process(nullptr, 0);
    c.process(x.data(), 0);
    c.process(x.data(), x.size());
    for (std::size_t i = 0; i < x.size(); ++i)
        CHECK(std::bit_cast<unsigned>(x[i]) == std::bit_cast<unsigned>(raw[i]));
    const auto p = fullChain();
    CHECK(c.prepare(rate, p)); CHECK(left.prepare(rate,p)); CHECK(right.prepare(rate,p));
    c.process(x.data(), x.size());
    for (auto block : {1u,32u,64u,128u,256u,512u,391u}) {
        auto y = raw;
        Audio z(y.size(),0.f);
        left.reset(); right.reset();
        for (std::size_t pos = 0; pos < y.size(); pos += block) {
            const auto len = std::min<std::size_t>(block, y.size()-pos);
            left.process(y.data()+pos,len);
            right.process(z.data()+pos,len);
        }
        CHECK(x == y);
        CHECK(std::all_of(z.begin(), z.end(), [](float s){ return s==0.f; }));
        CHECK(std::all_of(y.begin(), y.end(), [](float s){ return std::isfinite(s); }));
    }
    auto impulse = Audio(4096,0.f); impulse[0] = .2f;
    c.reset(); c.process(impulse.data(), impulse.size());
    CHECK(std::abs(impulse[0]) > .01f); // no lookahead buffer
    CHECK(std::abs(impulse.back()) < 1e-6f);
    std::array<float, 6> invalid{std::numeric_limits<float>::infinity(),
        -std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(), .125f};
    c.process(invalid.data(), invalid.size());
    CHECK(invalid[0]==0.f && invalid[1]==0.f && invalid[2]==0.f);
    for (float v : invalid) CHECK(std::isfinite(v));
    c.reset();
    auto restarted = raw;
    c.process(restarted.data(), restarted.size());
    CHECK(x==restarted);
}

void effectiveSettings(unsigned rate) {
    // Retain active filtering in both chains while changing only bypassed
    // controls. This isn't the all-neutral pass-through smoke above.
    Params before;
    before.hpfHz=75;
    before.eq[0]={280.,1.2,-2.};
    auto staged=before;
    staged.eq[1]={6200.,2.5,0.};
    staged.comp={-42.,1.,.5,19.};
    staged.deEss={8900.,0.};
    CHECK(before!=staged && sameEffectiveSettings(before,staged));

    auto original=sine(rate,280.);
    const auto upper=sine(rate,8900.);
    for (std::size_t i=0;i<original.size();++i) original[i]+=upper[i];
    auto expected=original, actual=original;
    Chain a,b;
    CHECK(a.prepare(rate,before) && b.prepare(rate,staged));
    a.process(expected.data(),expected.size());
    b.process(actual.data(),actual.size());
    for (std::size_t i=0;i<actual.size();++i)
        CHECK(std::bit_cast<unsigned>(actual[i])==std::bit_cast<unsigned>(expected[i]));

    // Enabling one formerly bypassed block or changing an active block
    // invalidates equality even if some specific real clips might not differ.
    auto eq=staged; eq.eq[1].db=2.;
    auto comp=staged; comp.comp.ratio=2.;
    auto deEss=staged; deEss.deEss.maxReductionDb=2.;
    auto gain=staged; gain.outputDb=-1.;
    for (const auto& enabled : {eq,comp,deEss,gain}) {
        CHECK(!sameEffectiveSettings(before,enabled));
        auto changed=original;
        CHECK(b.prepare(rate,enabled)); b.process(changed.data(),changed.size());
        CHECK(changed!=expected);
    }
    auto invalid=before; invalid.comp.attackMs=-.5;
    CHECK(!sameEffectiveSettings(invalid,invalid));
}

void spectrum(unsigned rate) {
    Params p;
    p.hpfHz = 80.;
    double hp20 = sineGain(rate,p,20.), hp80 = sineGain(rate,p,80.);
    CHECK(hp20 < -23.5); CHECK(std::abs(hp80 + 3.0103) < .01);
    CHECK(std::abs(sineGain(rate,p,1200.)) < .01);
    double worstError = 0.;
    for (double freq : {180., 2800., 8200., 15000.}) {
        for (double q : {.5,1.,3.}) {
            for (double gain : {-3.,-1.25,2.5,3.}) {
                p = {}; p.eq[0] = {freq,q,gain};
                const double error = std::abs(sineGain(rate,p,freq)-gain);
                worstError=std::max(worstError,error);
                CHECK(error < .03);
            }
        }
    }
    p = {}; p.deEss = {6800.,4.};
    const double high = sineGain(rate,p,6800.), low = sineGain(rate,p,500.);
    CHECK(high >= -4.001 && high < -3.95); CHECK(std::abs(low) < .01);
    p = {}; p.outputDb = -6.;
    CHECK(std::abs(sineGain(rate,p,1000)+6.) < .001);
    std::printf("%u Hz: HP20=%+.4f dB HP80=%+.4f dB worst EQ center error=%.7f dB "
                "deEss 6800=%+.4f dB 500=%+.4f dB\n",rate,hp20,hp80,worstError,high,low);
}

void compressor(unsigned rate) {
    double worstError = 0;
    for (auto ratio : {1.,1.5,2.,3.}) {
        for (double input : {-35.,-20.,-14.,-8.,-2.}) {
            Params p; p.comp={-20.,ratio,5.,100.};
            Chain c; CHECK(c.prepare(rate,p));
            Audio x(rate/2,static_cast<float>(amplitude(-35.)));
            std::fill(x.begin()+rate/10,x.end(),static_cast<float>(amplitude(input)));
            c.process(x.data(), x.size());
            const double expected = input <= -20. ? input : -20. + (input + 20.)/ratio;
            const double error = std::abs(db(x.back())-expected);
            CHECK(error < .01); worstError=std::max(worstError,error);
            if (input > -20. && ratio > 1.) CHECK(x[rate/10] > x.back());
        }
    }
    std::printf("%u Hz: worst steady compressor error=%.7f dB\n",rate,worstError);
}

void transitions(unsigned rate) {
    const auto p = fullChain();
    Chain a,b; CHECK(a.prepare(rate,p)); CHECK(b.prepare(rate,p));
    auto x = sine(rate,2700.), y = x;
    b.process(x.data(), x.size());
    for (std::size_t i=0; i<y.size(); i+=64) {
        CHECK(a.setParams(p)); CHECK(!a.transitioning());
        a.process(y.data()+i,std::min<std::size_t>(64,y.size()-i));
    }
    CHECK(x == y); // identical configuration leaves detector state undisturbed
    CHECK(a.prepare(rate));
    Params g; g.outputDb = -6.;
    CHECK(a.setParams(g));
    auto gain = Audio(1+rate/50,.2f);
    a.process(gain.data(), gain.size());
    for (std::size_t i=1; i<gain.size(); ++i) CHECK(gain[i]<=gain[i-1]);
    CHECK(std::abs(db(gain.back()/.2)+6.) < .001);
    CHECK(!a.transitioning());

    CHECK(a.prepare(rate)); CHECK(a.setParams(p));
    // Return to the current target while warming: must cancel with no output change.
    CHECK(a.setParams({})); CHECK(!a.transitioning());
    float test = .1f; a.process(&test,1); CHECK(test==.1f);

    CHECK(a.prepare(rate)); CHECK(b.prepare(rate)); CHECK(a.setParams(p)); CHECK(b.setParams(p));
    auto raw=sine(rate, 1300.);
    x=raw; y=raw;
    a.process(x.data(),x.size());
    for(std::size_t pos=0; pos<y.size(); pos+=37){
        CHECK(b.setParams(p));
        b.process(y.data()+pos, std::min<std::size_t>(37,y.size()-pos));
    }
    CHECK(x==y); CHECK(!a.transitioning() && !b.transitioning());

    // Constant signal isolates clicks/loudness bumps in the dual-bank crossfade.
    Params highPass; highPass.hpfHz = 80;
    CHECK(a.prepare(rate)); CHECK(a.setParams(highPass));
    x.assign(rate/8,.25f); a.process(x.data(),x.size());
    double maxStep = 0, maxAbs = 0;
    for (std::size_t i=1;i<x.size();++i){
        maxStep=std::max(maxStep,std::abs(double(x[i]-x[i-1])));
        maxAbs=std::max(maxAbs,std::abs(double(x[i])));
    }
    CHECK(maxStep < .0003); CHECK(maxAbs <= .25001);
    CHECK(!a.transitioning() && std::abs(x.back())<1e-7);

    CHECK(a.prepare(rate));
    for (unsigned i=0;i<100;++i) {
        CHECK(a.setParams((i%2 == 0) ? p : highPass));
        auto samples=std::array<float,401>{}; samples.fill(.1f);
        a.process(samples.data(),samples.size());
        for(float s:samples) CHECK(std::isfinite(s) && std::abs(s)<1.f);
    }
    CHECK(a.setParams({})); x.assign(rate/3,.25f); a.process(x.data(),x.size());
    CHECK(!a.transitioning() && x.back()==.25f);
    std::printf("%u Hz: repeated equal changes bit-exact, fade max step=%.7f, peak=%.7f\n",
                rate,maxStep,maxAbs);
}
} // namespace
int main() {
    validation();
    for (unsigned rate : {44100u,48000u}) {
        identityAndBlocks(rate);
        effectiveSettings(rate);
        spectrum(rate);
        compressor(rate);
        transitions(rate);
    }
    std::puts("PASS T1/T3 core: pass-through, spectral, dynamics, switch, malformed, channel, block and reset tests");
}
