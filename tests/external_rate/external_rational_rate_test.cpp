#include "core/routing/external_rational_rate.hpp"
#include "core/rack/async_clock_bridge.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <vector>

namespace rate=voxgleam::routing::external_rate;
namespace drift=voxgleam::rack::async_clock;
namespace {
using Buffer=std::array<float,rate::Converter::maxOutput>;
constexpr std::uint64_t src=(1ull<<39)+157,converted=(1ull<<44)+209;
void check(bool valid,const char* what) {if(!valid) throw std::runtime_error(what);}
bool zero(std::span<const float> a) {
    return std::ranges::all_of(a,[](float x){return x==0.f;});
}
std::uint64_t exactCount(std::uint64_t n,unsigned s,unsigned d) {
    return (n*d+s-1)/s;
}
struct Audio {std::vector<float> l,r; std::uint64_t limited{};};
Audio convert(const std::vector<float>& l,const std::vector<float>& r,unsigned in,unsigned out,
              std::span<const unsigned> chunks) {
    rate::Converter c;
    Buffer p{},q{};
    Audio round;
    check(c.prepareQuiescent({1,in,out,src,converted}),"prepare exact nominal ratio off callback");
    auto packet=[&](const rate::Packet& part) {
        check(part.outputKnown && part.status!=rate::Status::rejected &&
              part.first==converted+round.l.size() && part.frames<=p.size(),
              "sample epoch/absolute output count discontinuity");
        check(zero(std::span(p).subspan(part.frames)) && zero(std::span(q).subspan(part.frames)),
              "unused output tail retained a previous block");
        round.l.insert(round.l.end(),p.begin(),p.begin()+part.frames);
        round.r.insert(round.r.end(),q.begin(),q.begin()+part.frames);
        round.limited+=part.peakLimited;
    };
    const auto until=l.size();
    for(std::size_t i=0,k=0;i<until;++k) {
        const auto size=std::min<std::size_t>(chunks[k%chunks.size()],until-i);
        p.fill(.8f); q.fill(-.8f);
        packet(c.push(1,{src+i,true,false},{std::span(l).subspan(i,size),std::span(r).subspan(i,size)},{p,q}));
        i+=size;
        const auto interior=i>rate::Converter::lookahead?i-rate::Converter::lookahead:0;
        check(round.l.size()==exactCount(interior,in,out),"stream previously emitted unavailable future samples");
    }
    const auto end=c.flush(1,src+until,{p,q});
    packet(end);
    check(end.status==rate::Status::flushed && c.maySubmit(1) &&
          round.l.size()==exactCount(until,in,out) &&
          c.counters().sourceFrames==until && c.counters().convertedFrames==round.l.size(),
          "flush did not close the exact half-open nominal interval");
    check(!c.closeQuiescent(1,true) && c.revoke(1) &&
          !c.closeQuiescent(1,false) && c.closeQuiescent(1,true),
          "flushed packet ownership skipped revoke or drain");
    return round;
}
void timelineAndContinuity() {
    constexpr std::array<unsigned,1> packets{256};
    constexpr std::array<unsigned,7> ragged{1,3,129,256,63,17,128};
    for(const auto in:{44100u,48000u}) {
        const auto out=in==44100?48000u:44100u;
        std::vector<float> l(in+137),r(in+137);
        for(std::size_t i=0;i<l.size();++i) {
            l[i]=float(int((i*211)%4093)-2046)/8192.f;
            r[i]=float(int((i*337)%3001)-1500)/8192.f;
        }
        const auto rawL=l,rawR=r;
        const auto standard=convert(l,r,in,out,packets),shorter=convert(l,r,in,out,ragged);
        check(standard.l==shorter.l && standard.r==shorter.r &&
              standard.l.size()==exactCount(in+137,in,out) && l==rawL && r==rawR,
              "chunk partition changed phase, clips, or input copy");
    }
}
void filterAndLimiter() {
    constexpr std::array<unsigned,3> chunks{79,128,256};
    std::vector<float> l(12000,.375f),r(12000,-.125f);
    const auto dc=convert(l,r,44100,48000,chunks);
    for(std::size_t i=200;i+200<dc.l.size();++i)
        check(std::abs(dc.l[i]-.375f)<.00001f && std::abs(dc.r[i]+.125f)<.00001f,
              "phase bank changed DC gain or channel mapping");

    std::ranges::fill(l,0.f); std::ranges::fill(r,0.f);
    l[735]=.5f; // 735 * 160/147 is exactly 800 output frames.
    const auto impulse=convert(l,r,44100,48000,chunks);
    const auto peak=std::ranges::max_element(impulse.l);
    check(peak-impulse.l.begin()==800 && zero(impulse.r),"exact impulse location or stereo bleed");

    auto sine=[](double t,double f){return .55*std::sin(2*std::numbers::pi_v<double>*f*t);};
    for(const auto frequency:{15000.0,23000.0}) {
        for(std::size_t i=0;i<l.size();++i) l[i]=float(sine(double(i)/48000,frequency));
        const auto wave=convert(l,r,48000,44100,chunks);
        double energy=0.0,error=0.0;
        unsigned n=0;
        for(std::size_t i=240;i+240<wave.l.size();++i) {
            const auto d=wave.l[i]-sine(double(i)/44100,frequency);
            energy+=double(wave.l[i])*wave.l[i]; error+=d*d; ++n;
        }
        if(frequency<22050)
            check(std::sqrt(error/n)<.008,"passband level/phase visibly changed");
        else check(std::sqrt(energy/n)<.008,"out-of-band 23 kHz folded into the 44.1 kHz output");
    }

    for(std::size_t i=0;i<l.size();++i) {
        l[i]=(i/190)%2?rate::Converter::ceiling:-rate::Converter::ceiling;
        r[i]=l[i]*.5f;
    }
    const auto edges=convert(l,r,44100,48000,chunks);
    for(std::size_t i=0;i<edges.l.size();++i)
        check(std::abs(edges.l[i])<=rate::Converter::ceiling &&
              std::abs(edges.r[i]-.5f*edges.l[i])<.000001f,
              "FIR overshoot defeated linked output peak safety");
    check(edges.limited>0,"bounded linked-gain fixture never exercised overshoot");
}
void faults() {
    rate::Converter c;
    Buffer p{},q{};
    std::array<float,128> left{},right{};
    left.fill(.25f); right.fill(-.125f);
    check(!c.prepareQuiescent({1,44100,44100,src,converted}) &&
          !c.prepareQuiescent({1,96000,48000,src,converted}) && !c.maySubmit(1),"implicit fallback ratio");
    auto fresh=[&](rate::Id id) {return c.prepareQuiescent({id,44100,48000,src,converted});};
    check(fresh(1),"first external epoch");
    auto a=c.push(1,{src,true,false},{std::span(left).first(4),std::span(right).first(4)},{p,q});
    check(a.status==rate::Status::held && a.frames==0 && zero(p) && zero(q),"lookahead emitted without future data");
    p.fill(.6f);
    a=c.push(99,{src,true,false},{left,right},{p,q});
    check(a.status==rate::Status::rejected && zero(p) && c.counters().sourceFrames==4 && c.maySubmit(1),
          "stale native packet altered current converter");
    a=c.push(1,{src+5,true,false},{left,right},{p,q});
    check(a.state==rate::State::badTimeline && zero(p) && !c.maySubmit(1) &&
          c.closeQuiescent(1,true) && !fresh(1),"gap didn't revoke exact epoch");
    check(fresh(2),"new epoch after gap");
    p.fill(.6f); q.fill(.4f);
    a=c.push(2,{src,true,false},{left,right},{std::span(p).first(1),std::span(q).first(1)});
    check(a.state==rate::State::noSpace && a.frames==0 && p[0]==0.f && q[0]==0.f &&
          p[1]==.6f && c.counters().sourceFrames==0 && c.closeQuiescent(2,true),
          "undersized destination partially accepted input or overwrote its bounds");
    check(fresh(3),"new epoch after insufficient buffer");
    const auto before=left;
    a=c.push(3,{src,true,false},{left,right},{left,std::span(q).first(left.size())});
    check(!a.outputKnown && left==before && !c.maySubmit(3) && c.closeQuiescent(3,true),
          "output alias wrote the original source");
    check(fresh(4),"nonfinite epoch");
    right[11]=std::numeric_limits<float>::quiet_NaN();
    a=c.push(4,{src,true,false},{left,right},{p,q});
    check(a.state==rate::State::badSample && a.outputKnown && zero(p) && zero(q) &&
          c.closeQuiescent(4,true),"non-finite source emitted");
    right[11]=-.125f;
    check(fresh(5),"disconnect epoch");
    a=c.push(5,{src,true,false},{left,right},{p,q});
    check(a.ready() && c.revoke(5) && !c.maySubmit(5),"could submit packet after endpoint revoke");
    a=c.flush(5,src+left.size(),{p,q});
    check(!a.ready() && zero(p) && zero(q) && !c.closeQuiescent(5,false) && c.closeQuiescent(5,true),
          "disconnect emitted buffered tail or skipped retirement proof");
    check(fresh(6),"incorrect stop epoch");
    a=c.push(6,{src,true,false},{left,right},{p,q});
    check(a.ready(),"stop fixture");
    a=c.flush(6,src+left.size()+1,{p,q});
    check(a.state==rate::State::badTimeline && !a.ready() && zero(p) && c.closeQuiescent(6,true),
          "incorrect EOF emitted a shell take");
    constexpr auto max=std::numeric_limits<std::uint64_t>::max();
    check(c.prepareQuiescent({7,44100,48000,max-10,converted}),"near-wrap owner setup");
    a=c.push(7,{max-10,true,false},{left,right},{p,q});
    check(a.state==rate::State::range && zero(p) && c.closeQuiescent(7,true),"source frame range wrapped");
    check(c.prepareQuiescent({8,44100,48000,src,max-4}),"near-wrap output setup");
    a=c.push(8,{src,true,false},{left,right},{p,q});
    check(a.state==rate::State::range && zero(p) && c.closeQuiescent(8,true),"converted frame range wrapped");
}
void driftInterface() {
    // Deliberate fixture-only connection: the post-conversion producer
    // declares the sink's *nominal* rate. Its absolute first frame remains
    // a separate source counter; the sink supplies its own native positions.
    rate::Converter c;
    drift::Bridge fifo;
    check(c.prepareQuiescent({1,44100,48000,src,converted}) &&
          fifo.configureQuiescent(2,{48000,48000,rate::Converter::maxOutput,128,512,2048,200}),
          "explicit conversion + existing equal-nominal drift FIFO");
    std::array<float,128> left{},right{},sinkL{},sinkR{};
    left.fill(.25f); right.fill(-.125f);
    Buffer p{},q{};
    std::uint64_t input=0,output=0,srcDue=0,sinkDue=0;
    unsigned ready=0;
    while(input<768u*128u) {
        if(srcDue<=sinkDue) {
            const auto formed=c.push(1,{src+input,true,false},{left,right},{p,q});
            check(formed.outputKnown && formed.status!=rate::Status::rejected,
                  "fixed converter couldn't furnish drift input");
            if(formed.ready())
                check(fifo.push(2,{formed.first,true,false},{std::span(p).first(formed.frames),
                      std::span(q).first(formed.frames)})==drift::Code::accepted,
                      "variable rational packet didn't fit drift FIFO clock");
            srcDue+=128u*48000u;
            input+=128;
        } else {
            const auto got=fifo.pull(2,{(1ull<<47)+output,true,false},{sinkL,sinkR});
            check(got.outputKnown && (got.code==drift::Code::priming || got.code==drift::Code::ready),
                  "independent sink frame counter confused with converted source");
            if(got.code==drift::Code::ready) {
                ++ready;
                if(ready>8) check(std::abs(sinkL.back()-.25f)<.001f && std::abs(sinkR.back()+.125f)<.001f,
                                  "separate drift path contaminated the converted copy");
            } else check(zero(sinkL) && zero(sinkR),"priming was audible");
            sinkDue+=128u*44100u;
            output+=128;
        }
    }
    check(ready>800 && fifo.metrics().overruns==0 && fifo.metrics().underruns==0,
          "fixture failed to move both clocks");
    check(c.revoke(1) && fifo.reportStop(2) && c.closeQuiescent(1,true) &&
          fifo.closeQuiescent(2,drift::CloseAck::closedAndDrained),
          "isolated adapter close proofs");
}
}

int main() try {
    timelineAndContinuity();
    filterAndLimiter();
    faults();
    driftInterface();
    std::puts("PASS exact 147/160 nominal ratio, FIR pass/stop bands and limiter, bounded output, separate clocks");
    return 0;
} catch(const std::exception& e) {
    std::fprintf(stderr,"FAIL: %s\n",e.what());
    return 1;
}
