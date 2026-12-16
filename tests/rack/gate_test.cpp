#include "core/rack/gate.hpp"
#include <array>
#include <cstdio>
#include <limits>
#include <stdexcept>

namespace {
void require(bool ok,const char* message) { if (!ok) throw std::runtime_error(message); }
bool near(float a,float b) { return std::abs(a-b)<.0001f; }
}
int main() try {
    using namespace voxgleam::rack;
    for (const auto rate : {44100U,48000U}) {
        NoiseGate gate;
        float x=.3f;
        const auto one=[&](float y){x=y;gate.process({&x,1});return x;};
        require(one(.3f)==0.f, "unconfigured gate silent");
        require(gate.configure(rate,{}), "default configure");
        require(one(.3f)==.3f && one(-.4f)==-.4f && one(std::numeric_limits<float>::infinity())==0.f, "finite bit-exact bypass and bad sample silence");
        GateSettings s{true,-20,20,1,10,10};
        require(gate.configure(rate,s), "configure enabled");
        gate.reset();
        require(near(one(.01f),.001f), "settled range exactly -20 dB");
        require(one(.5f)<.2f, "opens gradually");
        for (unsigned i=0;i<rate/200;++i) one(.5f);
        require(near(gate.linearGain(),1), "settles at unity");
        one(.08f); // below the open threshold, above the close threshold
        for (unsigned i=0;i<rate/100;++i) require(near(one(.005f),.005f),"exact hold");
        one(.005f);
        require(gate.linearGain()<1.f && gate.linearGain()>.9f,"releases gradually after hold");
        for (unsigned i=0;i<rate/100;++i) one(.005f);
        require(near(gate.linearGain(),.1f),"release reaches configured floor");
        require(!gate.configure(rate,{true,-20,999,1,10,10}) && near(one(.005f),.0005f), "rejects bad config without disturbing last valid state");
        s.enabled=false; require(gate.configure(rate,s),"bypass");
        require(one(.01f)<.005f, "bypass fades out rather than jumps");
        for (unsigned i=0;i<rate/200+4;++i) one(.01f);
        require(one(.075f)==.075f,"unity bypass restored");
        s.enabled=true; require(gate.configure(rate,s),"gate on again");
        gate.reset();
        require(near(one(.01f),.001f),"gate rearmed at bounded floor");
        const auto finite=s.rangeDb;
        s.rangeDb=0.f; require(gate.configure(rate,s),"zero range");
        for (unsigned i=0;i<rate/200+4;++i) one(.01f);
        require(one(.075f)==.075f,"zero range must not strand a closed gate");
        s.rangeDb=finite;
        std::array<float,512> a,b;
        for (unsigned i=0;i<a.size();++i) a[i]=b[i]=(i>80&&i<180)?.3f:.01f;
        s.enabled=true;
        NoiseGate whole,split; require(whole.configure(rate,s)&&split.configure(rate,s),"reference prepare");
        whole.process(a);
        for (std::size_t i=0;i<b.size();i+=128) split.process(std::span(b).subspan(i,128));
        require(a==b,"block segmentation does not change gate decisions");
    }
    std::puts("PASS rack gate: threshold/hysteresis, hold, bounded range, fades, invalid inputs, bit-exact finite bypass and block invariance");
    return 0;
} catch (const std::exception& e) { std::fprintf(stderr,"%s\n",e.what()); return 1; }
