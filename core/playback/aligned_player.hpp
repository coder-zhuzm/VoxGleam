#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace voxgleam::playback {
struct Clip { const float* samples{}; std::size_t frames{}; };

// Mono, predecoded sources with a shared sample rate and range. Caller owns
// immutable pointers until the output callback has stopped. prepare() is cold
// only (no render or UI controls in flight). UI methods are lock-free.
class AlignedPlayer {
    static constexpr std::size_t noSeek = std::numeric_limits<std::size_t>::max();
    static_assert(std::atomic<std::size_t>::is_always_lock_free);
    static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
    static_assert(std::atomic<float>::is_always_lock_free);
    std::array<voxgleam::playback::Clip, 4> tracks{};
    std::array<float, 4> weights{};
    std::size_t count{}, length{}, cursor{}, target{}, fadeLength{}, remaining{};
    std::uint64_t processedTransport{};
    float gain = 1, gainStep{};
    std::atomic<std::size_t> selection{0}, pendingSeek{noSeek}, publishedCursor{0};
    std::atomic<std::uint64_t> transport{0};
    std::atomic<bool> looping{false};
    std::atomic<float> requestedGain{1};

public:
    using Clip = voxgleam::playback::Clip;
    bool prepare(const Clip* source, std::size_t n, unsigned rate) noexcept {
        if (!source || n == 0 || n > tracks.size() || rate < 8000 || rate > 192000 ||
            !source[0].frames || source[0].frames == noSeek) return false;
        for (std::size_t i = 0; i < n; ++i)
            if (!source[i].samples || source[i].frames != source[0].frames) return false;
        tracks.fill({});
        std::copy_n(source, n, tracks.begin());
        count = n; length = source[0].frames;
        cursor = target = remaining = 0;
        fadeLength = std::max<std::size_t>(1, rate / 125u); // ~8 ms
        gain = 1;
        gainStep = 1.f / static_cast<float>(std::max(1u, rate / 50u)); // up to 20 ms
        weights.fill(0); weights[0] = 1;
        selection.store(0); pendingSeek.store(noSeek); publishedCursor.store(0);
        transport.store(0); processedTransport = 0;
        looping.store(false); requestedGain.store(1);
        return true;
    }
    bool select(std::size_t index) noexcept {
        if (index >= count) return false;
        selection.store(index, std::memory_order_relaxed); return true;
    }
    bool seek(std::size_t frame) noexcept {
        if (!count || frame > length) return false;
        pendingSeek.store(frame, std::memory_order_release); return true;
    }
    void setPlaying(bool play) noexcept {
        auto old = transport.load();
        while (!transport.compare_exchange_weak(old, ((old + 2u) & ~std::uint64_t{1}) | std::uint64_t(play))) {}
    }
    bool isPlaying() const noexcept { return (transport.load() & 1u) != 0; }
    std::size_t position() const noexcept { return publishedCursor.load(std::memory_order_relaxed); }
    void setLooping(bool loop) noexcept { looping.store(loop, std::memory_order_relaxed); }
    void setGain(float scalar) noexcept {
        if (std::isfinite(scalar)) requestedGain.store(std::clamp(scalar, 0.f, 1.f), std::memory_order_relaxed);
    }
    void render(float* const* outputs, std::size_t channels, std::size_t frames) noexcept {
        const auto jump = pendingSeek.exchange(noSeek, std::memory_order_acq_rel);
        if (jump != noSeek) cursor = jump;
        auto command = transport.load();
        const bool play = (command & 1u) != 0;
        if (play && command != processedTransport && cursor == length && jump == noSeek) cursor = 0;
        processedTransport = command;
        const auto desired = selection.load(std::memory_order_relaxed);
        if (desired != target) {
            target = desired;
            remaining = play ? fadeLength : 0;
            if (!remaining) { weights.fill(0); weights[target] = 1; }
        }
        const auto volume = requestedGain.load(std::memory_order_relaxed);
        const auto loop = looping.load(std::memory_order_relaxed);
        for (std::size_t i = 0; i < frames; ++i) {
            float v = 0;
            if (play && count && (cursor < length || loop)) {
                if (cursor == length) cursor = 0;
                if (remaining) {
                    for (std::size_t j = 0; j < count; ++j)
                        weights[j] += (float(j == target) - weights[j]) / float(remaining);
                    --remaining;
                }
                for (std::size_t j = 0; j < count; ++j) {
                    if (weights[j] == 0) continue;
                    const auto x = tracks[j].samples[cursor];
                    v += std::isfinite(x) ? std::clamp(x, -1.f, 1.f) * weights[j] : 0.f;
                }
                gain += std::clamp(volume - gain, -gainStep, gainStep);
                v *= gain;
                ++cursor;
                if (loop && cursor == length) cursor = 0;
            }
            if (outputs)
                for (std::size_t c = 0; c < channels; ++c) if (outputs[c]) outputs[c][i] = v;
        }
        if (play && (!count || (cursor == length && !loop)))
            transport.compare_exchange_strong(command, (command + 2u) & ~std::uint64_t{1});
        publishedCursor.store(cursor, std::memory_order_relaxed);
    }
};
}
