#pragma once
#include "core/rack/callback.hpp"

namespace voxgleam::rack {

// Boundary for WASAPI/CoreAudio adapters. Each stream supplies exactly two
// already validated playback buffers and an explicitly selected capture slot.
// Endpoint acquisition and user/device negotiation live outside this class.
class DeviceBlock final {
public:
    DeviceBlock(unsigned physicalMicSlot, unsigned frames) noexcept
        : micSlot_(physicalMicSlot), frames_(frames) {}
    // Used before admission and after revocation too. On false, the adapter
    // must discard the native block (e.g. mark silent), not replay it.
    static bool silenceIfSafe(std::span<const float* const> capture,std::span<float* const> playback,
          unsigned count,std::span<const float> backingL={},std::span<const float> backingR={}) noexcept {
        // Do not touch unknown or aliased memory, even when trying to
        // silence. If unavailable to us the adapter must drop this block.
        if (!count || count>Mixer::maxFrames || capture.size()>32 || playback.size()!=2 ||
            !playback[0] || !playback[1] || overlaps(playback[0],playback[1],count)) {
            return false;
        }
        for (auto* in:capture) {
            if (in && (overlaps(in,playback[0],count)||overlaps(in,playback[1],count)))
                return false;
        }
        // The backing caller must supply readable spans; don't overwrite
        // their storage on a bad native shape either.
        if (overlaps(backingL,playback[0],count)||overlaps(backingL,playback[1],count)||
            overlaps(backingR,playback[0],count)||overlaps(backingR,playback[1],count))
            return false;
        std::fill_n(playback[0],count,0.f);
        std::fill_n(playback[1],count,0.f);
        return true;
    }
    Result process(CallbackBridge& bridge,Engine& engine,Id token,
          std::span<const float* const> capture,std::span<float* const> playback,
          unsigned count,std::span<const float> backingL={},std::span<const float> backingR={}) const noexcept {
        const auto error = [&]() {
            bridge.revoke(token);
            silenceIfSafe(capture,playback,count,backingL,backingR);
            return Result{Status::invalidBuffers,{}};
        };
        if ((frames_!=128&&frames_!=256)||count!=frames_||!token||playback.size()!=2||
            !playback[0]||!playback[1]||capture.size()>32||micSlot_>=capture.size()||!capture[micSlot_])
            return error();
        for (auto* in:capture) {
            if (in && (overlaps(in,playback[0],count)||overlaps(in,playback[1],count))) return error();
        }
        const Inputs ins{{capture[micSlot_],count},backingL,backingR};
        const Output outs{{playback[0],count},{playback[1],count}};
        if(!Mixer::buffersValid(ins,outs))return error();
        return bridge.process(engine,token,ins,outs);
    }
private:
    static bool overlaps(std::span<const float> input,const float* output,std::size_t count) noexcept {
        if (input.empty()||!output||!count) return false;
        const std::less<const float*> before;
        return before(input.data(),output+count) && before(output,input.data()+input.size());
    }
    static bool overlaps(const float* a,const float* b,std::size_t count) noexcept {
        return a && overlaps({a,count},b,count);
    }
    const unsigned micSlot_{},frames_{};
};
}
