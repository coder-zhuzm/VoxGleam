#pragma once
#include "core/rack/route.hpp"

namespace voxgleam::rack {

// The backend observes these values without mutating hardware. Rely on a
// verified common callback/clock, not friendly names or PnP container identity.
enum class Layout { unknown, planarFloat32, interleavedFloat32 };
enum class Clock { unknown, commonCallback, measuredShared, independent };
struct StreamFacts {
    DeviceRoute endpoint;
    unsigned inputRate{}, outputRate{}, inputFrames{}, outputFrames{};
    unsigned inputChannels{}, outputChannels{};
    Layout layout{Layout::unknown};
    Clock clock{Clock::unknown};
    bool activePair{}, explicitRoutingApproved{}, preparedInterleavingAdapter{};
};
enum class PlanState { ready, noConsent, endpointChanged, unsupportedFrameSize,
                       unsupportedRate, unsupportedLayout, unsupportedChannels, syncUnverified };
constexpr PlanState preflight(const DeviceRoute& selected, const StreamFacts& reported) noexcept {
    if (!reported.explicitRoutingApproved) return PlanState::noConsent;
    if (!reported.activePair || !selected.group || !selected.capture || !selected.playback ||
        reported.endpoint.group!=selected.group || reported.endpoint.capture!=selected.capture ||
        reported.endpoint.playback!=selected.playback) return PlanState::endpointChanged;
    if ((selected.rate!=44100 && selected.rate!=48000) ||
        selected.rate!=reported.inputRate || selected.rate!=reported.outputRate)
        return PlanState::unsupportedRate;
    if ((selected.frames!=128 && selected.frames!=256) ||
        selected.frames!=reported.inputFrames || selected.frames!=reported.outputFrames)
        return PlanState::unsupportedFrameSize;
    if (reported.layout!=Layout::planarFloat32 &&
        !(reported.layout==Layout::interleavedFloat32 && reported.preparedInterleavingAdapter))
        return PlanState::unsupportedLayout;
    if (selected.monoChannel>=reported.inputChannels || reported.inputChannels>32 ||
        reported.outputChannels!=2) return PlanState::unsupportedChannels;
    if (reported.clock!=Clock::commonCallback && reported.clock!=Clock::measuredShared)
        return PlanState::syncUnverified;
    return PlanState::ready;
}
}
