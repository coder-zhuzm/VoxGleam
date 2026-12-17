#pragma once
#include "core/rack/engine.hpp"

namespace voxgleam::rack {
// A stopped UI snapshot only. Unlike SendLevels::armed, enabled is an
// existing scene parameter and never grants a device lease.
struct SendDraft {
    SendSettings settings{};
    SendAmounts amounts{};

    [[nodiscard]] bool valid() const noexcept {
        return validSendSettings(settings) && validSendGain(amounts.delay,1.f) && validSendGain(amounts.room,1.f);
    }
    bool operator==(const SendDraft& other) const noexcept {
        return settings.delayMs==other.settings.delayMs && settings.delayFeedback==other.settings.delayFeedback &&
               settings.roomFeedback==other.settings.roomFeedback && amounts.enabled==other.amounts.enabled &&
               amounts.delay==other.amounts.delay && amounts.room==other.amounts.room;
    }
};

struct SendPreview {
    static constexpr unsigned rate=48000, binMs=5, durationMs=3000;
    struct Peak { float delay{},room{}; };
    std::array<Peak,durationMs/binMs> peaks{};
};

// Generated unit impulse only. Same DSP as the real wet return, but with a
// dedicated, never-live instance and a fresh epoch for each render. Each bin
// captures the maximum magnitude across the two channels, not their sum.
[[nodiscard]] inline SendPreview previewSends(Sends& dsp,const SendDraft& draft) noexcept {
    SendPreview preview;
    if (!draft.amounts.enabled || (!draft.amounts.delay && !draft.amounts.room) ||
        !draft.valid() || !dsp.prepare(SendPreview::rate,draft.settings)) return preview;
    constexpr auto frames=SendPreview::rate*SendPreview::binMs/1000;
    std::array<float,frames> mono{};
    std::array<std::array<float,frames>,4> wet;
    mono[0]=1.f;
    for (auto& peak:preview.peaks) {
        SendLevels level;
        if (!dsp.process(mono,wet[0],wet[1],wet[2],wet[3],true,draft.amounts.delay,draft.amounts.room,level))
            return {};
        peak={level.delay,level.room};
        mono[0]=0.f;
    }
    return preview;
}
}
