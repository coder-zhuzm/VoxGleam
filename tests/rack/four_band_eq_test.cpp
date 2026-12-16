#include "core/rack/four_band_eq.hpp"
#include "core/rack/scene.hpp"
#include <array>
#include <cstdio>
#include <memory>
#include <stdexcept>

namespace {
using namespace voxgleam::rack;
namespace four=four_eq;
void require(bool ok,const char* message) {if (!ok) throw std::runtime_error(message);}
constexpr four::Bands requested{{{73,.7,2.8},{310,1.2,-2.2},{2800,1.5,2.1},{11500,1.9,-2.4}}};

void draftAndOwner() {
    four::Draft d;
    const auto defaults=d.base();
    require(!d.dirty() && !d.flipBypass(),"initial scene is flat");
    require(!d.set(4,{1000,1,1}) && !d.set(1,{11000,4,1}) && !d.set(1,{40,1,9}),"invalid edit rejected");
    for (unsigned i=0;i<4;++i) require(d.set(i,requested[i]),"all four edits");
    require(d.dirty() && !d.sync(defaults) && d.values()==requested,"routine refresh does not steal local edits");
    require(d.flipBypass() && four::isFlat(d.values()) && d.locallyBypassed(),"all four bypass as zero gain");
    require(d.flipBypass() && d.values()==requested,"local bypass reversible");
    require(d.sync({{{1000,1,1},{80,1,-1},{500,1,1},{12000,2,0}}}) && !d.dirty(),"changed scene wins");
    require(std::abs(four::frequencyUnit(four::frequencyAt(.4))-.4)<1e-12,"log scale reversible");

    scene::Editor owner;
    require(owner.replacePeakEq(defaults,requested).error==scene::Error::locked,"unknown transport refuses commit");
    owner.recording(scene::Activity::idle);
    owner.streaming(scene::Activity::busy);
    require(owner.replacePeakEq(defaults,requested).error==scene::Error::locked,"streaming refuses commit");
    owner.streaming(scene::Activity::idle);
    auto retained=owner.snapshot().current;
    retained.mainGain=.63f;
    retained.effects.comp={-12,2,30,200};
    require(bool(owner.replace(retained)) && bool(owner.replacePeakEq(defaults,requested)),"stopped scene accepts atomically");
    const auto& config=owner.snapshot().current;
    require(four::join(config.effects.eq,config.extraEq)==requested && config.mainGain==.63f &&
        config.effects.comp==retained.effects.comp,"preserves other settings");
    require(owner.replacePeakEq(defaults,defaults).error==scene::Error::invalid,"stale draft cannot overwrite");
    require(four::join(config.effects.eq,config.extraEq)==requested,"failed compare left whole scene untouched");
}

void realCoreResponse() {
    for (unsigned rate:{44100U,48000U}) for (double hz:{73.,310.,1000.,2800.,11500.}) {
        scene::Editor owner;
        owner.recording(scene::Activity::idle); owner.streaming(scene::Activity::idle);
        require(bool(owner.replacePeakEq({},requested)),"commit exact bands");
        Engine engine;
        auto sends=std::make_unique<Sends>();
        CallbackControls controls;
        require(bool(owner.prepareBuiltins(engine,*sends,controls)) && !controls.mix.armed,"prepare is still disarmed");
        const DeviceRoute route{11,22,33,rate,128,0};
        require(engine.select(route),"synthetic route");
        auto lease=engine.confirm(route,true);
        require(engine.start(lease,{route,1,2,true}),"synthetic stream");
        std::array<float,128> in{},l{},r{};
        require(engine.process(lease,{in,{},{}},{l,r},controls.mix).status==Status::stopped,"prepare does not output");
        controls.mix.armed=true; // synthetic only, no actual device APIs
        double inPower=0,outPower=0;
        for (unsigned block=0;block<140;++block) {
            for (unsigned i=0;i<128;++i)
                in[i]=static_cast<float>(.04*std::sin(2*std::numbers::pi*hz*(block*128.+i)/rate));
            const auto result=engine.process(lease,{in,{},{}},{l,r},controls.mix);
            require(result.status==Status::ok && l==r,"same mixer path");
            if (block<25) continue;
            for (unsigned i=0;i<128;++i) {inPower+=in[i]*in[i]; outPower+=l[i]*l[i];}
        }
        require(std::abs(10*std::log10(outPower/inPower)-four::Response(requested,rate).at(hz))<.055,
            "analytic four-peak curve matches measured real rack engine");
    }
}
}
int main() try {
    draftAndOwner(); realCoreResponse();
    std::puts("PASS four-peak draft/lock/stale transaction and 10 real rack DSP comparisons; synthetic only.");
    return 0;
} catch(const std::exception& e) {
    std::fprintf(stderr,"%s\n",e.what()); return 1;
}
