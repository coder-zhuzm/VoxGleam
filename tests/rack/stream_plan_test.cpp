#include "core/rack/stream_plan.hpp"
#include <cstdio>

using namespace voxgleam::rack;
constexpr DeviceRoute plan{1,2,3,48000,128,1};
constexpr StreamFacts matching{plan,48000,48000,128,128,2,2,Layout::planarFloat32,Clock::commonCallback,true,true};
static_assert(preflight(plan,matching)==PlanState::ready);
static_assert([]{auto a=matching;a.explicitRoutingApproved=false;return preflight(plan,a)==PlanState::noConsent;}());
static_assert([]{auto a=matching;a.activePair=false;return preflight(plan,a)==PlanState::endpointChanged;}());
static_assert([]{auto a=matching;a.endpoint.playback=9;return preflight(plan,a)==PlanState::endpointChanged;}());
static_assert([]{auto a=matching;a.inputRate=44100;return preflight(plan,a)==PlanState::unsupportedRate;}());
static_assert([]{auto a=matching;a.outputFrames=256;return preflight(plan,a)==PlanState::unsupportedFrameSize;}());
static_assert([]{auto a=matching;a.layout=Layout::interleavedFloat32;return preflight(plan,a)==PlanState::unsupportedLayout;}());
static_assert([]{auto a=matching;a.layout=Layout::interleavedFloat32;a.preparedInterleavingAdapter=true;return preflight(plan,a)==PlanState::ready;}());
static_assert([]{auto a=matching;a.inputChannels=1;return preflight(plan,a)==PlanState::unsupportedChannels;}());
static_assert([]{auto a=matching;a.outputChannels=0;return preflight(plan,a)==PlanState::unsupportedChannels;}());
static_assert([]{auto a=matching;a.clock=Clock::unknown;return preflight(plan,a)==PlanState::syncUnverified;}());
static_assert([]{auto a=matching;a.clock=Clock::independent;return preflight(plan,a)==PlanState::syncUnverified;}());
static_assert([]{auto a=matching;a.clock=Clock::measuredShared;return preflight(plan,a)==PlanState::ready;}());

int main() {
    std::puts("PASS device preflight: explicit route, exact native stream format, physical mono/stereo, verified clock");
}
