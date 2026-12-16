#pragma once
#include "core/rack/route.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <functional>
#include <span>

namespace voxgleam::routing {

// Every tap is from the SAME callback clock and already aligned as needed.
// Voice is post strip / post inserts; wet returns contain vocal FX only.
// Backing is stereo and separate. Raw is optional and only protects the
// original capture buffer from aliasing; this module never reads samples
// from it, writes it, or sends it directly to any output.
struct BusTaps {
    std::span<const float> voice, backingLeft, backingRight, wetLeft, wetRight, raw;
};
struct Pairs { bool monitor{}, stream{}; }; // physically approved outside DSP
struct BusControls { bool enabled{}, mute{}; float gain{1.f}; };
struct DualControls {
    BusControls monitor, stream;
    bool monitorVoice{}; // Ear return off by default; backing is independent.
};
struct DualOutputs { rack::Output monitor, stream; };
enum class Status { ok, stopped, invalidBuffers, invalidControls, invalidSamples };
struct BusMeter { bool active{}; float peak{}; bool limited{}; };
struct DualResult {
    Status status{Status::stopped};
    // If false, NEVER submit either block: output shape or ownership was unsafe
    // even to clear. Otherwise a non-ok result has cleared all supplied lanes.
    bool outputValid{};
    BusMeter monitor, stream;
};

// One callback owner calls render(). Arm/set rate/set frames only after
// detaching and joining callbacks. revoke()/disarm() may be called concurrently
// by the device owner, including for a mid-block failure; the native adapter
// still owns the final transmit gate and already submitted samples.
class DualBus final {
public:
    [[nodiscard]] bool armQuiescent(rack::Id epoch, unsigned rate, unsigned frames,
                                   Pairs approved) noexcept {
        disarm();
        monitor_ = {}; stream_ = {};
        if (!epoch || epoch <= latest_ || (rate != 44100 && rate != 48000) ||
            (frames != 128 && frames != 256) || (!approved.monitor && !approved.stream))
            return false;
        latest_ = epoch;
        rate_ = rate;
        frames_ = frames;
        approved_ = approved;
        active_.store(epoch, std::memory_order_release);
        return true;
    }

    void disarm() noexcept { active_.store(0, std::memory_order_release); }
    bool revoke(rack::Id epoch) noexcept {
        return epoch && active_.compare_exchange_strong(epoch, 0, std::memory_order_acq_rel);
    }

    [[nodiscard]] DualResult render(rack::Id epoch, BusTaps t, DualOutputs out,
                                    const DualControls& controls) noexcept {
        const bool active = epoch && epoch == active_.load(std::memory_order_acquire);
        // Never change either output if it might destroy a tap, cross wires,
        // or otherwise overrun. A stale epoch never revokes a current one.
        if (!safeOutputs(t, out)) {
            revoke(epoch);
            return {Status::invalidBuffers, false, {}, {}};
        }
        const auto stop = [&](Status s) noexcept {
            silence(out.monitor); silence(out.stream);
            return DualResult{s, true, {}, {}};
        };
        if (!active) return stop(Status::stopped);
        if (!matches(out.monitor, approved_.monitor, frames_) ||
            !matches(out.stream, approved_.stream, frames_) || !validTaps(t, frames_)) {
            revoke(epoch);
            return stop(Status::invalidBuffers);
        }
        if ((controls.monitor.enabled && !approved_.monitor) ||
            (controls.stream.enabled && !approved_.stream) ||
            !validGain(controls.monitor.gain) || !validGain(controls.stream.gain)) {
            revoke(epoch);
            return stop(Status::invalidControls);
        }
        const bool mon = on(controls.monitor);
        const bool send = on(controls.stream);
        if ((mon || send) && !finiteTaps(t)) {
            revoke(epoch);
            return stop(Status::invalidSamples);
        }

        const float step = 2.f / (.005f * static_cast<float>(rate_));
        const auto m = renderBus(monitor_, mon, controls.monitorVoice, t, out.monitor,
                                 controls.monitor.gain, step, frames_);
        const auto s = renderBus(stream_, send, true, t, out.stream,
                                 controls.stream.gain, step, frames_);
        if (epoch != active_.load(std::memory_order_acquire))
            return stop(Status::stopped);
        return {Status::ok, true, m, s};
    }

private:
    static_assert(std::atomic<rack::Id>::is_always_lock_free);

    struct State { float master{}, voice{}; };
    using Lane = std::span<const float>;
    static bool has(rack::Output o) noexcept { return !o.left.empty() || !o.right.empty(); }
    static bool matches(rack::Output o, bool required, std::size_t n) noexcept {
        return required ? o.left.size() == n && o.right.size() == n : !has(o);
    }
    static void silence(rack::Output o) noexcept {
        std::fill(o.left.begin(), o.left.end(), 0.f);
        std::fill(o.right.begin(), o.right.end(), 0.f);
    }
    static bool overlaps(Lane a, Lane b) noexcept {
        if (a.empty() || b.empty()) return false;
        const std::less<const float*> before;
        return before(a.data(), b.data()+b.size()) && before(b.data(), a.data()+a.size());
    }
    static std::array<Lane,5> renderedTaps(BusTaps t) noexcept {
        return {t.voice,t.backingLeft,t.backingRight,t.wetLeft,t.wetRight};
    }
    static bool safeOutputs(BusTaps t, DualOutputs o) noexcept {
        auto safeShape = [](rack::Output pair) noexcept {
            return pair.left.size() == pair.right.size() && pair.left.size() <= rack::Mixer::maxFrames;
        };
        if (!safeShape(o.monitor) || !safeShape(o.stream)) return false;
        const std::array<Lane,4> outputs{o.monitor.left,o.monitor.right,o.stream.left,o.stream.right};
        for (std::size_t i=0;i<outputs.size();++i) {
            for (std::size_t j=i+1;j<outputs.size();++j)
                if (overlaps(outputs[i], outputs[j])) return false;
            if (overlaps(outputs[i], t.raw)) return false;
            for (const auto in : renderedTaps(t))
                if (overlaps(outputs[i], in)) return false;
        }
        return true;
    }
    static bool validTaps(BusTaps t, std::size_t n) noexcept {
        if (t.backingLeft.empty() != t.backingRight.empty() ||
            t.wetLeft.empty() != t.wetRight.empty() ||
            (!t.raw.empty() && t.raw.size() != n)) return false;
        for (const auto lane : renderedTaps(t))
            if (!lane.empty() && lane.size() != n) return false;
        return true;
    }
    static bool finiteTaps(BusTaps t) noexcept {
        for (const auto lane : renderedTaps(t))
            for (float s : lane)
                if (!std::isfinite(s)) return false;
        return true;
    }
    static bool validGain(float g) noexcept { return std::isfinite(g) && g >= 0.f && g <= 2.f; }
    static bool on(BusControls c) noexcept { return c.enabled && !c.mute; }
    static float approach(float value, float target, float step) noexcept {
        return value + std::clamp(target - value, -step, step);
    }
    static float sample(Lane lane, std::size_t i) noexcept {
        return lane.empty() ? 0.f : std::clamp(lane[i], -8.f, 8.f);
    }

    static BusMeter renderBus(State& state, bool running, bool hearVoice, BusTaps t,
                              rack::Output out, float gain, float step, unsigned n) noexcept {
        if (!running) { state = {}; silence(out); return {}; }
        if (!hearVoice) state.voice = 0.f; // close immediately, no FX tail escapes
        BusMeter meter{true,0.f,false};
        for (unsigned i=0;i<n;++i) {
            state.master = approach(state.master, gain, step);
            if (hearVoice) state.voice = approach(state.voice, 1.f, step);
            const float v = sample(t.voice,i);
            const float l = state.master * (sample(t.backingLeft,i) + state.voice*(v+sample(t.wetLeft,i)));
            const float r = state.master * (sample(t.backingRight,i) + state.voice*(v+sample(t.wetRight,i)));
            const float peak = std::max(std::abs(l), std::abs(r));
            constexpr float bound = rack::Mixer::ceiling; // Linked sample-peak safety, not dBTP.
            const float scale = peak > bound ? bound/peak : 1.f;
            out.left[i] = std::clamp(l*scale, -bound, bound);
            out.right[i] = std::clamp(r*scale, -bound, bound);
            meter.limited = meter.limited || peak > bound;
            meter.peak = std::max(meter.peak,std::max(std::abs(out.left[i]),std::abs(out.right[i])));
        }
        return meter;
    }

    std::atomic<rack::Id> active_{0};
    rack::Id latest_{};
    unsigned rate_{}, frames_{};
    Pairs approved_{};
    State monitor_{}, stream_{};
};

} // namespace voxgleam::routing
