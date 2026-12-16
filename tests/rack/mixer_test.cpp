#include "core/rack/mixer.hpp"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <new>
#include <stdexcept>

namespace {
thread_local bool watching{};
thread_local unsigned news{};
void* allocate(std::size_t n) {
    if (watching) ++news;
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void expect(bool ok, const char* what) { if (!ok) throw std::runtime_error(what); }
bool near(float a, float b) { return std::abs(a-b) < 0.0001f; }
}
void* operator new(std::size_t n) { return allocate(n); }
void* operator new[](std::size_t n) { return allocate(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

int main() try {
    using namespace voxgleam::rack;
    Mixer x;
    expect(!x.prepare(96000), "unsupported rate");
    for (auto rate : {44100U,48000U}) {
        expect(x.prepare(rate), "supported rate");
        for (const std::size_t n: {128U,256U}) {
            std::array<float,256> mic, left, right, outL, outR;
            mic.fill(.2f); left.fill(.1f); right.fill(-.04f);
            const auto view = [n](auto& a) { return std::span(a).first(n); };
            Inputs in{view(mic),view(left),view(right)};
            Output out{view(outL),view(outR)};
            Controls c;
            const auto run = [&]{ return x.process(in,out,c); };
            const auto tail = [&] { return n-1; };
            outL.fill(.4f); outR.fill(.4f);
            expect(run().status == Status::stopped && outL[0] == 0 && outR[tail()] == 0, "disarmed silence");
            c.armed = true;
            expect(run().status == Status::ok && std::abs(outL[0]) < .001f, "armed ramp");
            auto stats = run();
            expect(near(outL[tail()],.30f) && near(outR[tail()],.16f), "mono center and distinct stereo backing");
            expect(near(stats.levels.mic,.2f) && near(stats.levels.backing,.1f) && near(stats.levels.mix,.3f), "post fader peaks");
            c.mic.solo = true;
            run(); run();
            expect(near(outL[tail()],.2f) && near(outR[tail()],.2f), "mic solo");
            c.mic.mute = true;
            run(); run();
            expect(near(outL[tail()],0.f) && near(outR[tail()],0.f), "mute overrides own solo");
            c.mic = {}; c.backing.solo = true; c.backing.gain = .5f;
            run(); run();
            expect(near(outL[tail()],.05f) && near(outR[tail()],-.02f), "backing solo and fader");
            c = {}; c.armed = true;
            mic.fill(.6f); left.fill(.7f); right.fill(.05f);
            run(); stats = run();
            expect(stats.levels.limited && stats.levels.mix <= Mixer::ceiling && near(outL[tail()], Mixer::ceiling), "bounded output");
            expect(near(outR[tail()]/outL[tail()], .65f/1.3f), "common stereo peak scale");
            c.mainMute = true;
            expect(run().status == Status::stopped && outL[0] == 0 && outR[tail()] == 0, "main kill");
            c.mainMute = false;
            c.mainGain = std::numeric_limits<float>::quiet_NaN();
            expect(run().status == Status::invalidControls && outL[tail()] == 0, "bad control cannot sound");
            c.mainGain = .5f;
            mic.fill(std::numeric_limits<float>::infinity());
            left.fill(.2f); right.fill(0.f);
            run(); run();
            expect(near(outL[tail()],.1f) && near(outR[tail()],0.f), "bad samples and stereo isolation");
            const auto original = left[0];
            expect(x.process(in,{view(left),view(outR)},c).status == Status::invalidBuffers && left[0] == original, "input overlap rejected without mutating source");
            expect(x.process({view(mic),view(left),{}},out,c).status == Status::invalidBuffers, "no implicit backing mono upmix");
            expect(x.process(in,{std::span(outL).first(n-1),view(outR)},c).status == Status::invalidBuffers, "mismatched lengths rejected");
            c.mic.mute = true;
            watching = true;
            float energy = 0;
            for (unsigned k=0; k<1024; ++k) {
                c.backing.mute = k%64 < 32;
                energy += run().levels.mix;
            }
            watching = false;
            expect(energy > 0 && news == 0, "no ordinary C++ allocation in callback");
        }
    }
    std::puts("PASS rack mixer: 44.1/48 kHz, 128/256 buffers, center/routing, controls, peaks, linked ceiling, fail-silent, original buffers, 4096 blocks without ordinary C++ allocations");
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr,"%s\n", e.what());
    return 1;
}
