#include "core/rack/engine.hpp"
#include <array>
#include <cstdio>
#include <stdexcept>

namespace {
void expect(bool value,const char* error) { if(!value) throw std::runtime_error(error); }
bool near(float a,float b) { return std::abs(a-b)<.0001f; }
}
int main() try {
    using namespace voxgleam::rack;
    DeviceRoute route{10,20,30,48000,128,0};
    Observation check{route,2,2,true};
    Engine engine;
    Controls controls; controls.armed=true;
    std::array<float,128> mic,backL,backR,left,right;
    mic.fill(.01f); backL.fill(.1f); backR.fill(-.04f);
    auto run=[&](Id id){return engine.process(id,{mic,backL,backR},{left,right},controls);};
    expect(engine.configure({true,-20,20,1,10,10},{}),"configure mic gate");
    expect(engine.select(route),"select");
    const auto token=engine.confirm(route,true);
    expect(token && run(token).status==Status::stopped && left.back()==0.f,"cannot process during open");
    expect(engine.start(token,check),"verified open");
    run(token);
    auto report=run(token);
    expect(report.status==Status::ok && near(left.back(),.101f) && near(right.back(),-.039f),"mic gate feeds only the centered mic; backing unchanged");
    expect(near(report.levels.mic,.001f)&&near(report.levels.backing,.1f)&&near(mic.back(),.01f),"post FX meter and source preserved");
    const auto first=left.back();
    expect(run(token+999).status==Status::stopped && left.back()==0.f,"stale invocation silent");
    run(token);
    expect(near(left[0],first),"stale block did not reset live gains");
    controls.mainMute=true;
    expect(run(token).status==Status::stopped && left[0]==0.f,"kill at start of block");
    controls.mainMute=false;
    run(token);
    expect(std::abs(left[0]) < .001f,"new gain starts with ramp");
    expect(engine.process(token,{mic,backL,backR},{mic,right},controls).status==Status::invalidBuffers && near(mic.back(),.01f),"original input alias rejected");
    expect(run(token).status==Status::stopped,"invalid buffer revokes route");
    expect(engine.select(route),"explicit retry");
    const auto fresh=engine.confirm(route,true);
    expect(fresh!=token && engine.start(fresh,check),"new route token");
    voxgleam::dsp::Params fx; fx.outputDb=6.f;
    expect(engine.configure({},fx),"verified reusable chain on mic bus");
    mic.fill(.1f); backL.fill(0.f); backR.fill(.1f);
    for (int i=0;i<30;i++) run(fresh);
    expect(near(left.back(),.199526f)&&near(right.back(),.299526f),"FX affects only mic, then stereo mix");
    engine.fault(fresh,RouteFault::disconnected);
    expect(run(fresh).status==Status::stopped && left.back()==0.f && right.back()==0.f,"loss clears both outputs");
    std::puts("PASS rack engine: gate/effects on mic only, backing isolation, disarmed/late/mute/lost silence and alias rejection");
    return 0;
} catch(const std::exception& e) {std::fprintf(stderr,"%s\n",e.what());return 1;}
