#pragma once
#include "../analysis/analyze.hpp"
#include <voxgleam/chain.hpp>
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>
#include <vector>

namespace voxgleam::recommend {
struct Candidate {
    std::string id;
    dsp::Params params{};
    std::vector<std::string> evidence;
};
inline std::vector<Candidate> propose(const analysis::Result& a, const std::string& goal) {
    if(!a.usable) return {};
    Candidate natural{"natural",{},{}}, clear{"clear",{},{}}, warm{"warm",{},{}};
    const bool rumble=a.rumbleFrames>=50&&a.rumbleFrames>=a.voicedSec*8;
    const bool dynamics=a.levelSpread>=7;
    const bool lowPresence=a.lowPresenceFrames>=100&&a.lowPresenceFrames>=a.voicedSec*25;
    const bool sibilance=a.sibilants>=2;
    for(auto* c:{&natural,&clear,&warm}) {
        if(rumble) {
            c->params.hpfHz=60;
            c->evidence.emplace_back("low_band_energy_with_higher_f0");
        }
        if(dynamics) {
            const double threshold=std::clamp(a.levelMedian+3,-50.,-4.);
            c->params.comp={threshold,c==&natural?1.35:c==&clear?1.6:1.9,c==&warm?10.:18.,110.};
            c->evidence.emplace_back("voiced_level_spread");
        }
    }
    if(lowPresence) {
        clear.params.eq[0]={2800.,1.1,sibilance?.75:1.5};
        clear.evidence.emplace_back("low_presence_proxy");
    }
    if(sibilance) {
        clear.params.deEss={6800.,1.25};
        warm.params.deEss={6800.,2.5};
        for(auto* c:{&clear,&warm}) c->evidence.emplace_back("high_unvoiced_contrast");
    }
    if(a.medianPresence>-8.) {
        warm.params.eq[0]={3200.,1.35,-1.};
        warm.evidence.emplace_back("strong_presence_proxy");
    }
    std::vector<Candidate> result;
    for(auto& c:{natural,clear,warm}) {
        if(!c.evidence.empty()) result.push_back(c);
    }
    auto requested=[&](const auto& c){return c.id==(goal=="clarity"?"clear":goal=="warmth"?"warm":"natural");};
    std::stable_partition(result.begin(),result.end(),requested);
    return result;
}
} // namespace voxgleam::recommend
