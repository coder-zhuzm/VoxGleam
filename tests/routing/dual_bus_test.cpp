#include "core/routing/dual_bus.hpp"
#include "core/recording/stem_take.hpp"
#include <cstdio>
#include <cstdlib>
#include <new>
#include <random>
#include <stdexcept>
#include <tuple>

using namespace voxgleam::routing;
namespace rack = voxgleam::rack;
namespace rec = voxgleam::recording;
namespace fs = std::filesystem;

namespace {
thread_local bool watching{};
thread_local unsigned allocations{};
void* allocate(std::size_t n) {
    if (watching) ++allocations;
    if (auto* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void check(bool ok,const char* what) { if (!ok) throw std::runtime_error(what); }
bool approx(float a,float b) { return std::abs(a-b)<1e-6f; }
using Lane = std::array<float,256>;
struct Frame {
    Lane voice, backL, backR, wetL, wetR, raw, recordL, recordR, monL, monR, sendL, sendR;
    Frame() {
        voice.fill(.25f); backL.fill(.125f); backR.fill(-.25f);
        wetL.fill(.0625f); wetR.fill(.125f); raw.fill(-.375f);
        recordL.fill(.4375f); recordR.fill(.125f);
    }
    BusTaps taps(std::size_t n=256) const {
        return {prefix(voice,n),prefix(backL,n),prefix(backR,n),
                prefix(wetL,n),prefix(wetR,n),prefix(raw,n)};
    }
    DualOutputs outs(std::size_t n=256) {
        return {pair(monL,monR,n),pair(sendL,sendR,n)};
    }
    static std::span<const float> prefix(const Lane& l,std::size_t n) {
        return std::span(l).first(n);
    }
    static rack::Output pair(Lane& l,Lane& r,std::size_t n) {
        return {std::span(l).first(n),std::span(r).first(n)};
    }
    void poison() { monL.fill(.99f); monR.fill(.99f); sendL.fill(.99f); sendR.fill(.99f); }
    bool quiet(std::size_t n=256) const {
        auto zeros = [n](const Lane& x) { return std::ranges::all_of(prefix(x,n),[](float s){return s==0.f;}); };
        return zeros(monL) && zeros(monR) && zeros(sendL) && zeros(sendR);
    }
};
constexpr DualControls both{{true,false,1.f},{true,false,1.f},true};
constexpr auto start = (1ull<<34)+17;
struct Scratch {
    fs::path path = fs::temp_directory_path() /
        ("vg-bus-test-" + std::to_string(std::random_device{}()));
    Scratch() { check(fs::create_directory(path), "reserve test directory"); }
    ~Scratch() { std::error_code ec; fs::remove_all(path,ec); }
};

void signalPath(const fs::path& folder) {
    Frame f;
    DualBus bus;
    f.poison();
    const auto initial = bus.render(0,f.taps(),f.outs(),both);
    check(initial.status==Status::stopped && initial.outputValid && f.quiet(),
          "no output before approval (even with enabled UI controls)");
    check(bus.armQuiescent(1,48000,256,{true,true}),"same-clock explicit arm");
    f.poison();
    check(bus.render(1,f.taps(),f.outs(),{}).status==Status::ok && f.quiet(),"both closed by default");
    rec::StemTake take(folder,{48000,start,{true,false,true,true}});
    check(take.status()==rec::TakeStatus::capturing,"explicit separate recording");
    const auto block = [&](unsigned number, const DualControls& c) {
        watching = true;
        const auto r = bus.render(1,f.taps(),f.outs(),c);
        const auto enqueue = take.push({start+number*256,256,f.raw,{},{f.wetL,f.wetR},{f.recordL,f.recordR}});
        watching = false;
        check(r.status==Status::ok && r.outputValid && enqueue && allocations==0,
              "callback/result or ordinary C++ allocation");
        return r;
    };
    const auto m0=block(0,both);
    check(m0.monitor.active && m0.stream.active && approx(m0.monitor.peak,.4375f) &&
          m0.stream.peak==m0.monitor.peak && f.sendL==f.monL && f.sendR==f.monR,
          "both buses receive the separate, aligned taps");
    const auto refL=f.sendL, refR=f.sendR;
    auto hearing=both; hearing.monitorVoice=false;
    const auto m1=block(1,hearing);
    check(f.sendL.back()==refL.back() && f.sendR.back()==refR.back() &&
          std::ranges::all_of(f.sendL,[](float x){return approx(x,.4375f);}) &&
          std::ranges::all_of(f.sendR,[](float x){return approx(x,.125f);}),
          "ear-return changes leaked into stream");
    check(std::ranges::all_of(f.monL,[](float x){return x==.125f;}) &&
          std::ranges::all_of(f.monR,[](float x){return x==-.25f;}) &&
          m1.monitor.peak==.25f && m1.stream.peak==.4375f,
          "local monitor did not instantaneously lose ONLY voice and FX");
    hearing.monitorVoice=true;
    block(2,hearing);
    check(f.monL.front()>.125f && f.monL.front()<.14f && f.monL.back()==.4375f &&
          f.sendL.front()==.4375f, "fade in local voice only");
    hearing.monitor.mute=true;
    const auto m3=block(3,hearing);
    check(!m3.monitor.active && m3.monitor.peak==0.f && f.monL.front()==0.f &&
          m3.stream.active && f.sendL.front()==.4375f, "local bus mute affected stream");
    hearing=both; hearing.stream.mute=true;
    const auto m4=block(4,hearing);
    check(m4.monitor.active && f.monL.back()==.4375f && !m4.stream.active &&
          m4.stream.peak==0.f && f.sendL.front()==0.f && f.sendR.back()==0.f,
          "stream bus mute affected monitor");
    check(take.finish(start+5*256).status==rec::TakeStatus::published,"publish separate aligned recording");
    for (const auto& [name, channel, expected] : {
            std::tuple{"raw.wav",0u,-.375f},std::tuple{"wet.wav",0u,.0625f},std::tuple{"wet.wav",1u,.125f},
            std::tuple{"mix.wav",0u,.4375f},std::tuple{"mix.wav",1u,.125f}}) {
        voxgleam::app::detail::WavSource wav(folder/name);
        const auto data=wav.decode({0,5*256},{},channel).samples;
        check(std::ranges::all_of(data,[=](float x){return x==expected;}),
            "either output mute leaked into independent PCM24 takes");
    }
}

void gainAndLimit() {
    DualBus bus;
    Frame f;
    check(bus.armQuiescent(10,44100,128,{true,true}),"44.1k/128");
    f.voice.fill(.75f); f.wetL.fill(.25f); f.wetR.fill(.125f);
    f.backL.fill(.5f); f.backR.fill(-.375f);
    auto c=both; c.monitor.gain=.25f; c.stream.gain=2.f;
    auto r=bus.render(10,f.taps(128),f.outs(128),c);
    // Check real converged output, not merely reported meter fields.
    check(r.status==Status::ok && r.monitor.active && r.stream.active &&
          !r.monitor.limited && r.stream.limited && approx(r.monitor.peak,.375f) &&
          approx(r.stream.peak,rack::Mixer::ceiling) &&
          approx(f.monL[127],.375f) && approx(f.monR[127],.125f) &&
          approx(f.sendL[127],rack::Mixer::ceiling) &&
          approx(f.sendR[127],rack::Mixer::ceiling/3.f),
          "independent gain/meter, or stereo-linked sample-peak limiter");
    c.monitor.gain=2.f; c.stream.gain=.125f;
    check(bus.render(10,f.taps(128),f.outs(128),c).status==Status::ok,"gain transition");
    r=bus.render(10,f.taps(128),f.outs(128),c);
    check(r.monitor.limited && !r.stream.limited && approx(r.stream.peak,.1875f) &&
          approx(f.sendR[127],.0625f), "gain/limiter state not independent");
}

void errors() {
    DualBus bus;
    Frame f;
    check(!bus.armQuiescent(1,32000,256,{true,true}) &&
          !bus.armQuiescent(1,48000,512,{true,true}) &&
          !bus.armQuiescent(1,48000,256,{}), "conservative arm");
    const auto alone=DualOutputs{f.outs().monitor,{}};
    check(bus.armQuiescent(1,48000,256,{true,false}),"local pair only");
    DualControls justMonitor{{true,false,1.f},{},true};
    check(bus.render(1,f.taps(),alone,justMonitor).status==Status::ok &&
          f.monL.back()==.4375f,"local route needs no stream destination");
    auto s=bus.render(1,f.taps(),alone,both);
    check(s.status==Status::invalidControls && s.outputValid && f.monL.back()==0.f &&
          bus.render(1,f.taps(),alone,justMonitor).status==Status::stopped,
          "request to enable unapproved pair failed closed");
    check(!bus.armQuiescent(1,48000,256,{true,true}),"old epoch reused");
    check(bus.armQuiescent(2,48000,256,{true,true}),"fresh epoch");
    f.poison();
    s=bus.render(1,f.taps(),f.outs(),both);
    check(s.status==Status::stopped && f.quiet() && !bus.revoke(1) &&
          bus.render(2,f.taps(),f.outs(),both).status==Status::ok,"stale epoch altered current route");
    auto malformed=f.taps(); malformed.wetRight={};
    s=bus.render(2,malformed,f.outs(),both);
    check(s.status==Status::invalidBuffers && s.outputValid && f.quiet() &&
          bus.render(2,f.taps(),f.outs(),both).status==Status::stopped,"missing stereo half");
    check(bus.armQuiescent(3,48000,256,{true,true}),"third epoch");
    auto bad=both; bad.stream.gain=std::numeric_limits<float>::infinity();
    f.poison(); s=bus.render(3,f.taps(),f.outs(),bad);
    check(s.status==Status::invalidControls && s.outputValid && f.quiet(),"invalid gain leaking audio");
    check(bus.armQuiescent(4,48000,256,{true,true}),"fourth epoch");
    f.poison(); f.wetL[250]=std::numeric_limits<float>::quiet_NaN();
    s=bus.render(4,f.taps(),f.outs(),both);
    check(s.status==Status::invalidSamples && s.outputValid && f.quiet(),
          "bad insert return must fail closed, even in last samples");
    f.wetL[250]=0.f;
    check(bus.armQuiescent(5,48000,256,{true,true}),"fifth epoch");
    f.poison(); auto aliased=f.outs(); aliased.stream.left=aliased.monitor.right;
    s=bus.render(5,f.taps(),aliased,both);
    check(s.status==Status::invalidBuffers && !s.outputValid &&
          f.monR.back()==.99f && f.sendR.back()==.99f &&
          bus.render(5,f.taps(),f.outs(),both).status==Status::stopped,
          "aliased native buffers must be rejected and dropped without writing");
    check(bus.armQuiescent(6,48000,256,{true,true}),"sixth epoch");
    f.poison(); aliased=f.outs(); aliased.monitor.left=f.raw;
    s=bus.render(6,f.taps(),aliased,both);
    check(s.status==Status::invalidBuffers && !s.outputValid && f.raw.back()==-.375f,
          "never clear/write raw capture memory");
    check(bus.armQuiescent(7,48000,256,{false,true}),"stream-only explicit arm");
    const auto sendOnly=DualOutputs{{},f.outs().stream};
    DualControls justStream{{},{true,false,1.f},false};
    s=bus.render(7,f.taps(),sendOnly,justStream);
    check(s.status==Status::ok && !s.monitor.active && s.stream.active &&
          f.sendL.back()==.4375f,"stream-only pair does not require local monitor");
    check(bus.revoke(7) && !bus.revoke(7),"revoke exactly once");
    f.poison(); s=bus.render(7,f.taps(),f.outs(),both);
    check(s.status==Status::stopped && s.outputValid && f.quiet(),"revocation silenced output");
}
} // namespace

void* operator new(std::size_t n) { return allocate(n); }
void* operator new[](std::size_t n) { return allocate(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p,std::size_t) noexcept { std::free(p); }
void operator delete[](void* p,std::size_t) noexcept { std::free(p); }

int main() try {
    Scratch root;
    signalPath(root.path/"take");
    gainAndLimit();
    errors();
    std::puts("PASS dual bus: local voice+FX isolation, independent stream/gain/meters/ceiling, "
              "unaltered PCM24 recording, and invalid/aliased/stale routes fail closed");
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr,"FAIL: %s\n",e.what());
    return 1;
}
