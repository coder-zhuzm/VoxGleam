#include "core/rack/async_clock_bridge.hpp"
#include "core/routing/dual_bus.hpp"
#include "core/routing/take_graph.hpp"
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

namespace a=voxgleam::rack::async_clock;
namespace bus=voxgleam::routing;
namespace rack=voxgleam::rack;
using a::Code;
namespace {
void check(bool ok,const char* label) { if (!ok) throw std::runtime_error(label); }
constexpr a::Budget budget{48000,48000,256,128,512,1024,250};
constexpr a::Stamp at(a::Epoch frame) noexcept { return {frame,true,false}; }
using Block=std::array<float,128>;
void checkZero(const Block& l,const Block& r,const char* message) {
    const auto zero=[](const Block& x) {
        return std::all_of(x.begin(),x.end(),[](float y){return y==0.f;});
    };
    check(zero(l)&&zero(r),message);
}
void boundedFaults() {
    a::Bridge b;
    auto invalid=budget; invalid.captureRate=44100;
    static_assert(budget.queueBudgetUs()==21334);
    check(!b.configureQuiescent(1,invalid),"nominal rate mismatch");
    invalid=budget; invalid.maxFill=65535;
    check(!b.configureQuiescent(1,invalid),"outsize bounded FIFO");
    invalid=budget; invalid.targetFill=897;
    check(!b.configureQuiescent(1,invalid),"no producer burst headroom");
    invalid=budget; invalid.maxPpm=251;
    check(!b.configureQuiescent(1,invalid),"exceeds correction budget");
    check(b.configureQuiescent(1,budget),"basic configuration");
    Block l{},r{},outL{},outR{};
    l.fill(.2f); r.fill(-.4f);
    outL.fill(.3f); outR.fill(.6f);
    check(b.pull(1,at(0),{outL,outR}).code==Code::priming,"startup prime");
    checkZero(outL,outR,"no output before startup");
    check(b.push(1,at(100),{l,r})==Code::accepted,"real packet");
    check(b.push(1,at(227),{l,r})==Code::invalidClock,"repeated capture frame");
    check(!b.accepts(1) && b.metrics().state==Code::invalidClock,"capture fault latched");
    outL.fill(.3f); outR.fill(.6f);
    check(b.pull(1,at(128),{outL,outR}).code==Code::stale,"late render on target epoch");
    checkZero(outL,outR,"late event cannot transmit");
    check(!b.closeQuiescent(1,a::CloseAck::unknown) &&
          !b.closeQuiescent(1,a::CloseAck::failed) &&
          !b.configureQuiescent(2,budget),"no guessed close receipt");
    check(b.closeQuiescent(1,a::CloseAck::closedAndDrained) &&
          !b.configureQuiescent(1,budget) && b.configureQuiescent(2,budget),
          "reset only to fresh generation");
    check(!b.reportStop(1) && b.push(1,at(0),{l,r})==Code::stale && b.accepts(2),
          "old callbacks cannot revoke replacement");
    outL.fill(.2f); outR.fill(.3f);
    check(b.pull(2,at(123),{outL,outR}).code==Code::priming,"new empty queue");
    checkZero(outL,outR,"no previous epoch audio");
    check(b.pull(2,{251,false,false},{outL,outR}).code==Code::invalidClock,
          "unknown render clock");
    check(b.closeQuiescent(2,a::CloseAck::closedAndDrained) && b.configureQuiescent(3,budget),
          "new generation");
    check(b.push(3,{5,true,true},{l,r})==Code::invalidClock,"driver discontinuity");
    check(b.closeQuiescent(3,a::CloseAck::closedAndDrained) && b.configureQuiescent(4,budget),
          "new generation");
    check(b.push(4,at(std::numeric_limits<a::Epoch>::max()-127),{l,r})==Code::invalidClock,
          "clock counter overflow");
    check(b.closeQuiescent(4,a::CloseAck::closedAndDrained) && b.configureQuiescent(5,budget),
          "new generation");
    r[82]=std::numeric_limits<float>::infinity();
    check(b.push(5,at(0),{l,r})==Code::badSamples && !b.metrics().capturedFrames,
          "invalid packet must not publish prefix");
    check(b.closeQuiescent(5,a::CloseAck::closedAndDrained) && b.configureQuiescent(6,budget),
          "new generation");
    r[82]=std::numeric_limits<float>::quiet_NaN();
    check(b.push(6,at(0),{l,r})==Code::badSamples && !b.metrics().capturedFrames,"reject NaN");
    check(b.closeQuiescent(6,a::CloseAck::closedAndDrained) && b.configureQuiescent(7,budget),
          "new generation");
    r[82]=-9.f;
    check(b.push(7,at(0),{l,r})==Code::badSamples,"reject out of headroom samples");
    check(b.closeQuiescent(7,a::CloseAck::closedAndDrained) && b.configureQuiescent(8,budget),
          "new generation");
    outL.fill(123.f);
    const auto alias=b.pull(8,at(0),{outL,outL});
    check(!alias.outputKnown && alias.code==Code::badBuffer && outL.front()==123.f,
          "unsafe alias: must drop, not overwrite");
    check(b.closeQuiescent(8,a::CloseAck::closedAndDrained) && b.configureQuiescent(9,budget),
          "new generation");
    r.fill(-.4f);
    for (unsigned i=0;i<8;++i)
        check(b.push(9,at(i*128),{l,r})==Code::accepted,"bounded fills");
    check(b.metrics().peakBuffered==1024 && b.push(9,at(1024),{l,r})==Code::overflow,
          "capacity budget overflow");
    check(b.metrics().overruns==1 && b.metrics().renderedFrames==0,"overflow metrics");
    check(b.closeQuiescent(9,a::CloseAck::closedAndDrained) && b.configureQuiescent(10,budget),
          "new generation");
    Code starve=Code::priming;
    for (unsigned i=0;i<200 && starve==Code::priming;++i)
        starve=b.pull(10,at(i*128),{outL,outR}).code;
    check(starve==Code::underflow && b.metrics().underruns==1,"startup clock timeout");
    checkZero(outL,outR,"startup fail closed");
}
void noMonitorLeakOrReplay() {
    // Real D6 mixer, consumer timeline. Bridged capture enters only voice,
    // neither the monitor channel nor an auto-approval input.
    a::Bridge clock;
    bus::DualBus mixer;
    bus::TakeGraph graph;
    check(clock.configureQuiescent(11,budget),"bridge ready");
    check(!graph.connectQuiescent({11,48000,128,rack::Clock::independent,true,
                                   {true,true},{true,true}}),"bridge is not common callback proof");
    check(mixer.armQuiescent(11,48000,128,{true,true}),"simulated explicitly approved sinks");
    Block capL{},capR{},micL{},micR{},bL{},bR{},wetL{},wetR{},earL{},earR{},sendL{},sendR{};
    capL.fill(.35f); capR.fill(-.18f);
    bL.fill(.10f); bR.fill(.06f);
    wetL.fill(.02f); wetR.fill(.06f);
    for (unsigned i=0;i<4;++i)
        check(clock.push(11,at(2000+i*128),{capL,capR})==Code::accepted,"primed voices");
    const bus::DualOutputs out{{earL,earR},{sendL,sendR}};
    bus::DualControls controls{{true,false,1.f},{true,false,1.f},false};
    const auto handoff=[&](a::Epoch t) {
        const auto input=clock.pull(11,at(t),{micL,micR});
        if (input.code!=Code::ready || !input.outputKnown || !clock.accepts(11)) {
            // Future backend must drop before reusing a prior bus block. The
            // existing mixer knows how to zero safe output and gate both sinks.
            mixer.revoke(11);
            return mixer.render(11,{},out,{});
        }
        return mixer.render(11,{micL,bL,bR,wetL,wetR,{}},out,controls);
    };
    check(handoff(0).status==bus::Status::ok && handoff(128).status==bus::Status::ok,"bridged DSP");
    check(std::abs(earL.back()-.10f)<.0001f && std::abs(earR.back()-.06f)<.0001f &&
          std::abs(sendL.back()-.47f)<.0001f && std::abs(sendR.back()-.47f)<.0001f &&
          std::abs(micR.back()+.18f)<.0001f,"stream voice/wet must not leak to ear return");
    unsigned t=256;
    bus::DualResult secured;
    for (;t<1024;t+=128) {
        secured=handoff(t);
        if (secured.status!=bus::Status::ok) break;
    }
    check(secured.outputValid && secured.status==bus::Status::stopped &&
          clock.metrics().state==Code::underflow && clock.metrics().underruns==1,"real underflow gates");
    checkZero(micL,micR,"no resampler replay");
    checkZero(earL,earR,"no monitor replay");
    checkZero(sendL,sendR,"no stream replay");
    check(clock.push(11,at(2512),{capL,capR})==Code::stale,"no automatic underrun recovery");
    check(handoff(t+128).status==bus::Status::stopped,"no late bus restart");
}
void simulate(unsigned rate,unsigned frames,int driftPpm) {
    constexpr unsigned seconds=1800;
    constexpr a::Epoch million=1'000'000;
    constexpr std::array<unsigned,7> capturePacket{160,80,160,256,144,96,144};
    a::Bridge bridge;
    auto b=budget; b.captureRate=b.renderRate=rate; b.renderFrames=frames;
    b.targetFill=768; b.maxFill=1536;
    check(bridge.configureQuiescent(1,b),"simulation configuration");
    std::array<float,256> l{},r{},o{},p{};
    a::Epoch capEnd=0,pulls=0,active=0;
    std::size_t burst=0;
    float previous=-1.f;
    unsigned cuspSteps=0, lateTicks=0;
    int slope=0;
    double latePpmSum=0;
    const auto outL=std::span<float>(o).first(frames),outR=std::span<float>(p).first(frames);
    const auto stretch=static_cast<a::Epoch>(static_cast<int>(million)+driftPpm);
    for (a::Epoch renderStart=0;renderStart<static_cast<a::Epoch>(rate)*seconds;renderStart+=frames) {
        // Deterministic independent clocks. Capture arrives when its packet
        // ends; its firstFrame is a different timeline and never aligned by ID.
        while ((capEnd+capturePacket[burst])*million<=renderStart*stretch) {
            const auto count=capturePacket[burst];
            for (unsigned i=0;i<count;++i) {
                const auto phase=(capEnd+i)%32768;
                l[i]=.2f+static_cast<float>(std::min(phase,32768-phase))*.00001f;
                r[i]=-2.f*l[i];
            }
            if (bridge.push(1,at(capEnd+1'000'000),{std::span(l).first(count),std::span(r).first(count)})
                !=Code::accepted) throw std::runtime_error("simulated producer fault");
            capEnd+=count;
            burst=(burst+1)%capturePacket.size();
        }
        const auto res=bridge.pull(1,at(renderStart+8'000'000),{outL,outR});
        ++pulls;
        if (!active && res.code==Code::priming) continue;
        if (res.code!=Code::ready || !res.outputKnown) throw std::runtime_error("simulated consumer fault");
        ++active;
        if (renderStart>=static_cast<a::Epoch>(seconds-60)*rate) {
            ++lateTicks;
            latePpmSum+=bridge.metrics().correctionPpm;
        }
        for (unsigned i=0;i<frames;++i) {
            const auto v=o[i];
            const auto delta=v-previous;
            // Continuous triangular ramp. Assert each interior frame
            // advances once, neither repeating a block nor jumping lanes.
            if (v>.36378f || v<.20006f) {
                if (++cuspSteps>14) throw std::runtime_error("replay at ramp cusp");
                slope=0;
            } else if (previous>=0.f) {
                cuspSteps=0;
                const int sign=delta>0.f?1:-1;
                if (std::abs(delta)<=8e-6f || std::abs(delta)>=1.2e-5f ||
                    (slope && sign!=slope)) throw std::runtime_error("repeated or skipped sample");
                slope=sign;
            }
            if (!(v>=.2f && v<=.364f && std::abs(p[i]+2.f*v)<1e-6f))
                throw std::runtime_error("non-finite or crossed clock sample");
            previous=v;
        }
    }
    const auto m=bridge.metrics();
    const double averagedPpm=latePpmSum/lateTicks;
    std::cout<<"rate="<<rate<<" block="<<frames<<" duration="<<seconds<<"s drift="<<driftPpm
             <<"ppm -> 60s-average correction="<<averagedPpm<<"ppm (last "<<m.correctionPpm<<") queue="<<m.buffered
             <<" peak="<<m.peakBuffered<<" outputFrames="<<m.renderedFrames<<" priming="<<pulls-active<<" xruns="<<m.overruns+m.underruns<<std::endl;
    check(pulls-active<10 && m.renderedFrames==active*frames && m.capturedFrames==capEnd &&
          m.state==Code::accepted && m.underruns==0 && m.overruns==0 &&
          m.buffered>=512 && m.buffered<=1024 && m.peakBuffered<=b.maxFill &&
          std::abs(averagedPpm-driftPpm)<=8,"simulation convergence/bounds");
}
void exceedsDriftBudget(int driftPpm,Code expected) {
    a::Bridge b;
    check(b.configureQuiescent(1,budget),"drift fault config");
    Block l{},r{},o{},p{};
    l.fill(.4f); r.fill(-.4f);
    a::Epoch cap=0;
    double correction=0;
    constexpr a::Epoch million=1'000'000;
    const auto stretch=static_cast<a::Epoch>(static_cast<int>(million)+driftPpm);
    for (a::Epoch t=0;t<120*static_cast<a::Epoch>(48000);t+=128) {
        while ((cap+128)*million<=t*stretch) {
            const auto c=b.push(1,at(cap),{l,r});
            if (c!=Code::accepted) {
                check(c==expected && c==Code::overflow && b.metrics().overruns==1 &&
                      correction==budget.maxPpm,"positive drift outside envelope");
                check(b.pull(1,at(t),{o,p}).code==Code::stale,"producer overflow did not gate render");
                checkZero(o,p,"producer overflow resent prior block");
                return;
            }
            cap+=128;
        }
        const auto res=b.pull(1,at(t),{o,p});
        if (res.code==Code::underflow) {
            check(expected==res.code && b.metrics().underruns==1 && correction==-static_cast<int>(budget.maxPpm),
                  "negative drift outside envelope");
            checkZero(o,p,"consumer underflow resent prior block");
            return;
        }
        check(res.code==Code::ready || res.code==Code::priming,"unexpected extreme-drift state");
        correction=b.metrics().correctionPpm;
    }
    throw std::runtime_error("out-of-envelope drift did not terminate");
}
void parallel() {
    constexpr unsigned packets=4000;
    Block i{},j{},o{},p{}; i.fill(.3f);j.fill(-.6f);
    a::Bridge bridge;
    check(bridge.configureQuiescent(1,budget),"parallel init");
    std::atomic<unsigned> consumed{0};
    std::atomic<bool> failed{false};
    // Rendezvous defines safe workload, not bridge progress. Producer can
    // copy the next packet while the consumer interpolates a previous one.
    const auto waitUntil=[&](auto predicate) {
        while (!failed.load()&&!predicate()) std::this_thread::yield();
        return !failed.load();
    };
    std::thread produce([&] {
        for (unsigned n=0;n<packets+4;++n) {
            if (!waitUntil([&]{return n<consumed.load()+5;})) return;
            if (bridge.push(1,at(n*128),{i,j})!=Code::accepted) {failed=true;return;}
        }
    });
    for (unsigned n=0;n<packets;++n) {
        if (!waitUntil([&]{return bridge.metrics().capturedFrames>=(n+4)*128;})) break;
        const auto r=bridge.pull(1,at(1'000'000+n*128),{o,p});
        if (r.code!=Code::ready || o.front()!=.3f || o.back()!=.3f ||
                                   p.front()!=-.6f || p.back()!=-.6f) {failed=true;break;}
        consumed.store(n+1);
    }
    produce.join();
    check(!failed.load() && consumed==packets && bridge.metrics().renderedFrames==packets*128,
          "SPSC concurrent wrap");
}
} // namespace

int main(int argc,char**) try {
    boundedFaults(); noMonitorLeakOrReplay(); parallel();
    exceedsDriftBudget(1200,Code::overflow);
    exceedsDriftBudget(-1200,Code::underflow);
    if (argc==1) {
        simulate(48000,128,50);
        simulate(44100,256,-100);
    }
    std::cout<<"PASS native-device-free two-clock FIFO, lifecycle, faults, real DualBus isolation\n";
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
