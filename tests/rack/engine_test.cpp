#include "core/rack/engine.hpp"
#include <array>
#include <cstdio>
#include <numbers>
#include <memory>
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
    const std::array<float,4> centers{125,500,2200,8500};
    for (auto rate: {44100U,48000U}) {
        // Each real coefficient slot is controlled and measurable. Enable one
        // band at a time and compare its center in the fully wired rack graph.
        for (int band=0;band<4;++band) {
            Engine trial;
            auto selected=route; selected.rate=rate;
            auto actual=check; actual.route=selected;
            voxgleam::dsp::Params p;
            std::array<voxgleam::dsp::Eq,2> more{};
            const auto setting=voxgleam::dsp::Eq{centers[band],1.1,3};
            if (band<2) p.eq[band]=setting; else more[band-2]=setting;
            expect(trial.configure({},p,more),"valid four-band controls");
            const auto before=more;
            more[1].db=15;
            expect(!trial.configure({},p,more),"invalid extra band rejected as a unit");
            more=before;
            expect(trial.select(selected),"select EQ test route");
            const auto t=trial.confirm(selected,true);
            expect(trial.start(t,actual),"start EQ test");
            backL.fill(0); backR.fill(.04f);
            double beforePower=0, afterPower=0;
            for (unsigned block=0;block<160;++block) {
                for (unsigned i=0;i<mic.size();++i)
                    mic[i]=static_cast<float>(.09*std::sin(2*std::numbers::pi*centers[band]*(128*block+i)/rate));
                const auto rendered=trial.process(t,{mic,backL,backR},{left,right},controls);
                expect(rendered.status==Status::ok,"four-band rendered");
                if (block<40) continue;
                for (unsigned i=0;i<mic.size();++i) {
                    beforePower+=double(mic[i])*mic[i]; afterPower+=double(left[i])*left[i];
                    expect(near(right[i]-left[i],.04f),"backing avoided four-band EQ");
                }
            }
            expect(std::abs(10*std::log10(afterPower/beforePower)-3)<.06,"all four bands deliver selected gain");
        }
    }
    for (auto rate:{44100U,48000U}) {
        auto duckEngine=std::make_unique<Engine>();
        auto chosen=route; chosen.rate=rate;
        auto observed=check; observed.route=chosen;
        expect(duckEngine->configureBackingDuck({true,-30.f,6.f,.5f,5.f,8.f}),"prepare optional duck");
        expect(!duckEngine->configureBackingDuck({true,-30.f,80.f,.5f,5.f,8.f}),"reject invalid duck range");
        expect(duckEngine->select(chosen),"select duck route");
        auto id=duckEngine->confirm(chosen,true);
        expect(duckEngine->start(id,observed),"verify duck route");
        auto renderDuck=[&] {
            return duckEngine->process(id,{mic,backL,backR},{left,right},controls);
        };
        mic.fill(0.f); backL.fill(.1f); backR.fill(-.05f);
        for (int i=0;i<5;++i) renderDuck();
        expect(near(left.back(),.1f) && near(right.back(),-.05f),"quiet mic preserves independent stereo");
        mic.fill(.2f);
        expect(renderDuck().status==Status::ok,"render detector");
        const float attenuation=std::pow(10.f,-6.f/20.f);
        expect(near(left.back(),.2f+.1f*attenuation) && near(right.back(),.2f-.05f*attenuation),
               "attack reaches target on backing only");
        mic.fill(0.f);
        renderDuck();
        expect(near(left.back(),.1f*attenuation),"hold keeps backing down in a short gap");
        for (int i=0;i<8;++i) renderDuck();
        expect(near(left.back(),.1f),"release restores backing after quiet");
        mic.fill(.2f); controls.mic.mute=true;
        for (int i=0;i<8;++i) renderDuck();
        expect(near(left.back(),.1f) && near(right.back(),-.05f),"muted mic does not duck");
        controls.mic.mute=false; controls.backing.solo=true;
        for (int i=0;i<8;++i) renderDuck();
        expect(near(left.back(),.1f),"backing solo does not duck");
        controls.backing.solo=false;
        renderDuck();
        expect(near(left.back(),.2f+.1f*attenuation),"unmuted mic can duck again");
        duckEngine->fault(id,RouteFault::disconnected);
        expect(renderDuck().status==Status::stopped && near(left.back(),0.f),"unplug clears ducked outputs");
        expect(duckEngine->select(chosen),"choose replacement after disconnect");
        id=duckEngine->confirm(chosen,true);
        expect(duckEngine->start(id,observed),"fresh device");
        mic.fill(0.f);
        for (int i=0;i<5;++i) renderDuck();
        expect(near(left.back(),.1f),"no old duck attenuation survives reconnect");
        expect(near(backL[0],.1f)&&near(backR[0],-.05f),"backing input stays untouched");
    }
    auto sends=std::make_unique<Sends>();
    Engine withFx;
    expect(withFx.useSends(sends.get(),{20,.4f,.6f}),"attach preallocated wet pair");
    expect(withFx.select(route),"select wet test route");
    const auto rt=withFx.confirm(route,true);
    expect(withFx.start(rt,check)&&!withFx.useSends(nullptr),"prepared sends topology cannot change live");
    mic.fill(0); backL.fill(.02f); backR.fill(.03f);
    const SendAmounts echo{true,1,0};
    auto render=[&] { return withFx.process(rt,{mic,backL,backR},{left,right},controls,echo); };
    for (int j=0;j<3;++j) render();
    mic[0]=.4f; render(); mic[0]=0;
    for (int j=1;j<7;j++) render();
    render(); // the impulse lands at output frame 960: block 7, sample 64
    expect(near(left[64],.22f)&&near(right[64],.23f),"centered wet delay goes to master without touching stereo backing");
    mic[0]=.4f; render(); mic[0]=0;
    controls.mic.mute=true;
    for (int j=0;j<16;j++) { render(); expect(near(left[64],.02f)&&near(right[64],.03f),"muting mic cuts send tails but not backing"); }
    controls.mic.mute=false;
    render();
    expect(near(left[64],.02f),"no stale tail after releasing mic mute");
    std::puts("PASS rack engine: gate/effects on mic only, backing isolation, four measured EQ bands, separate wet returns, disarmed/late/mute/lost silence and alias rejection");
    return 0;
} catch(const std::exception& e) {std::fprintf(stderr,"%s\n",e.what());return 1;}
