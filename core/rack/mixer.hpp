#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <functional>
#include <span>

namespace voxgleam::rack {
// No device ownership or cross-thread publication: one owner calls prepare,
// reset, and process, and passes an immutable control snapshot per block.
struct Strip { float gain{1.0f}; bool mute{}; bool solo{}; };
struct Controls {
    bool armed{}; // Device/session owner must explicitly arm each connection.
    Strip mic, backing;
    float mainGain{1.0f};
    bool mainMute{};
};
struct Inputs {
    std::span<const float> mic; // Selected physical mono channel only.
    std::span<const float> left, right; // Require a stereo pair, or neither.
    std::span<const float> wetLeft{}, wetRight{}; // Optional effect returns; never routed through backing fader.
};
struct Output { std::span<float> left, right; };
struct Levels { float mic{}, backing{}, mix{}; bool limited{}; };
enum class Status { ok, stopped, invalidBuffers, invalidControls };
struct Result { Status status{}; Levels levels; };

class Mixer final {
public:
    static constexpr float ceiling = 0.8912509f; // -1 dBFS sample peak, not dBTP.
    static constexpr std::size_t maxFrames = 2048;

    bool prepare(unsigned rate) noexcept {
        rate_ = (rate == 44100 || rate == 48000) ? rate : 0;
        reset();
        return rate_ != 0;
    }
    void reset() noexcept { micGain_ = backingGain_ = mainGain_ = 0.0f; }
    static bool buffersValid(Inputs in, Output out) noexcept { return validBuffers(in,out); }
    Result process(Inputs in, Output out, const Controls& c) noexcept {
        if (!validBuffers(in, out)) {
            reset();
            // Caller must drop the block; don't touch aliased/input memory.
            return {Status::invalidBuffers, {}};
        }
        const auto stop = [&](Status status) {
            reset();
            std::fill(out.left.begin(), out.left.end(), 0.0f);
            std::fill(out.right.begin(), out.right.end(), 0.0f);
            return Result{status, {}};
        };
        if (rate_ == 0 || !c.armed || c.mainMute) return stop(Status::stopped);
        if (!validGain(c.mic.gain) || !validGain(c.backing.gain) || !validGain(c.mainGain))
            return stop(Status::invalidControls);
        const bool solo = c.mic.solo || c.backing.solo;
        const float micTarget = !c.mic.mute && (!solo || c.mic.solo) ? c.mic.gain : 0.0f;
        const float backingTarget = !c.backing.mute && (!solo || c.backing.solo) ? c.backing.gain : 0.0f;
        // Fixed 5 ms worst-case slew from silence to +6 dB linear gain.
        const float step = 2.0f / (.005f * static_cast<float>(rate_));
        Levels result;
        for (std::size_t i = 0; i < out.left.size(); ++i) {
            micGain_ = approach(micGain_, micTarget, step);
            backingGain_ = approach(backingGain_, backingTarget, step);
            mainGain_ = approach(mainGain_, c.mainGain, step);
            const float mic = micGain_ * sample(in.mic, i);
            const float l = backingGain_ * sample(in.left, i);
            const float r = backingGain_ * sample(in.right, i);
            result.mic = std::max(result.mic, std::abs(mic));
            result.backing = std::max(result.backing, std::max(std::abs(l), std::abs(r)));
            const float mixedL = mainGain_ * (mic + l + sample(in.wetLeft,i));
            const float mixedR = mainGain_ * (mic + r + sample(in.wetRight,i));
            const float peak = std::max(std::abs(mixedL), std::abs(mixedR));
            const float scale = peak > ceiling ? ceiling / peak : 1.0f;
            result.limited = result.limited || peak > ceiling;
            // Guard the final floating-point rounding; both channels share the ratio.
            out.left[i] = std::clamp(mixedL * scale, -ceiling, ceiling);
            out.right[i] = std::clamp(mixedR * scale, -ceiling, ceiling);
            result.mix = std::max(result.mix, std::max(std::abs(out.left[i]), std::abs(out.right[i])));
        }
        return {Status::ok, result};
    }
private:
    static bool validGain(float gain) noexcept { return std::isfinite(gain) && gain >= 0 && gain <= 2; }
    static float approach(float old, float to, float step) noexcept {
        return old + std::clamp(to - old, -step, step);
    }
    static float sample(std::span<const float> lane, std::size_t i) noexcept {
        if (lane.empty() || !std::isfinite(lane[i])) return 0.0f;
        return std::clamp(lane[i], -8.0f, 8.0f);
    }
    static bool overlaps(std::span<const float> a, std::span<const float> b) noexcept {
        if (a.empty() || b.empty()) return false;
        const std::less<const float*> before;
        return before(a.data(), b.data() + b.size()) && before(b.data(), a.data() + a.size());
    }
    static bool validBuffers(Inputs in, Output out) noexcept {
        const auto n = out.left.size();
        const auto matches = [n](std::span<const float> lane) { return lane.empty() || lane.size() == n; };
        if (n == 0 || n > maxFrames || out.right.size() != n || !matches(in.mic) || !matches(in.left)
            || !matches(in.right) || !matches(in.wetLeft) || !matches(in.wetRight) ||
            in.left.empty() != in.right.empty() || in.wetLeft.empty() != in.wetRight.empty()) return false;
        return !overlaps(out.left, out.right) && !overlaps(out.left, in.mic)
            && !overlaps(out.left, in.left) && !overlaps(out.left, in.right)
            && !overlaps(out.right, in.mic) && !overlaps(out.right, in.left) && !overlaps(out.right, in.right)
            && !overlaps(out.left, in.wetLeft) && !overlaps(out.left, in.wetRight)
            && !overlaps(out.right, in.wetLeft) && !overlaps(out.right, in.wetRight);
    }
    unsigned rate_{};
    float micGain_{}, backingGain_{}, mainGain_{};
};
}
