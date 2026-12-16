#include "apps/desktop/device_timing.hpp"
#include <cmath>
#include <iostream>

namespace t=desktop::device_timing;
using namespace std::chrono_literals;
int main() {
    constexpr t::Time read{};
    constexpr t::Observation nominal{t::Source::coreAudioCatalog,48000,128,8,read};
    constexpr t::Observation callback{t::Source::coreAudioVerifiedBlock,44100,256,8,read};
    constexpr t::Observation shared{t::Source::wasapiSharedPeriod,48000,256,9,read};
    bool ok=true;
    unsigned checks{};
    const auto require=[&](bool b,const char* label) {
        ++checks;
        if (!b) { std::cerr<<"FAIL: "<<label<<'\n'; ok=false; }
    };
    const auto amount=[&](const t::Observation& o,std::uint64_t rev,t::Time now,double want,const char* why) {
        const auto value=t::estimate(o,rev,now);
        require(value && value->source==o.source && value->rate==o.rate && value->frames==o.frames &&
            std::abs(value->milliseconds-want)<1e-6,why);
    };
    amount(nominal,8,read,2.66666666667,"48 kHz 128-frame nominal Core Audio buffer");
    amount(callback,8,read+125ms,5.80498866213,"44.1 kHz 256-frame verified callback");
    amount(shared,9,read+29s,5.33333333333,"48 kHz 256-frame WASAPI shared engine period");
    require(!t::estimate(nominal,8,read+30s),"catalog threshold expired");
    require(!t::estimate(callback,8,read+1s),"callback threshold expired");
    require(!t::estimate(shared,9,read+30s),"inspection threshold expired");
    require(!t::estimate(shared,8,read),"old revision cannot be reused");
    require(!t::estimate(shared,0,read),"unknown selected revision");
    require(!t::estimate(shared,9,read-1ms),"clock rollback / future receipt");
    require(!t::estimate({t::Source::coreAudioCatalog,48000,128,8,{}},8,read),"missing observed time");
    require(!t::estimate({t::Source::none,48000,128,8,read},8,read),"unknown measurement source");
    require(!t::estimate({static_cast<t::Source>(255),48000,128,8,read},8,read),"invalid measurement source");
    require(!t::estimate({t::Source::coreAudioCatalog,0,128,8,read},8,read),"unknown rate");
    require(!t::estimate({t::Source::wasapiSharedPeriod,96000,128,8,read},8,read),"rate outside accepted path");
    require(!t::estimate({t::Source::coreAudioVerifiedBlock,44100,0,8,read},8,read),"missing frame count");
    require(!t::estimate({t::Source::wasapiSharedPeriod,48000,8192,8,read},8,read),"wrong period");
    require(!t::estimate({t::Source::wasapiSharedPeriod,48000,128,9,t::Time::min()},9,t::Time::max()),
            "extreme stale stamp must not overflow");
    amount({t::Source::coreAudioVerifiedBlock,44100,256,8,t::Time::max()},8,t::Time::max(),
           5.80498866213,"expiry cannot overflow at the largest supported timestamp");
    if (ok) std::cout<<"PASS: "<<checks<<" device timing format and freshness checks\n";
    return ok?0:1;
}
