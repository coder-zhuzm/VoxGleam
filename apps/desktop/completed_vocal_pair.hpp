#pragma once
#include "core/recording/raw_input_take.hpp"
#include "core/recording/checkpoint_sha256.hpp"
#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <utility>
#include <vector>

namespace voxgleam::desktop::completed_vocal {
namespace raw = recording::raw_input;

// Private, serialized publisher -> worker handoff. None of these values come
// from a filename, the UI, a timer, another take or a reopened directory.
struct Ticket {
    raw::Id owner{}, intent{}, lease{}, savedVersion{};
    friend bool operator==(const Ticket&,const Ticket&) = default;
    [[nodiscard]] bool valid() const noexcept { return owner && intent && lease && savedVersion; }
};
struct Receipt {
    Ticket ticket;
    raw::Drain drain{raw::Drain::unknown};
    raw::Finished finished{};
    unsigned rate{};
    // Independent digests of PCM24 payloads computed by the publishing writer.
    // Hashing bytes returned by the snapshot reader to manufacture these values
    // is not evidence. Copy this struct before handing it to the worker.
    std::string rawPcmSha, wetPcmSha;
};
enum class Lane { rawInput, printedVocal };
struct StereoFrame { float left{}, right{}; };

// Immutable, loaded together or not at all. A synchronous **worker** validator,
// not RT/UI code or a file picker: the platform must supply snapshots from its
// held, verified original group; relinquish any mutable aliases when moving
// in the snapshots. Report unavailable if that producer is absent.
// No paths, device controls, playback commands, mutable cursors or effects here.
class Pair final {
public:
    Pair(Pair&&) noexcept = default;
    Pair& operator=(Pair&&) noexcept = default;
    Pair(const Pair&) = delete;
    Pair& operator=(const Pair&) = delete;

    [[nodiscard]] static std::optional<Pair> prepare(const Ticket& expected, const Receipt& received,
            std::vector<char> rawWav, std::vector<char> wetWav, std::stop_token stop={}) noexcept try {
        const auto& d=received.finished;
        if (stop.stop_requested() || !expected.valid() || received.ticket!=expected ||
            received.drain!=raw::Drain::closedAndDrained || d.lease!=expected.lease ||
            d.kind!=raw::RecordingKind::rawAndPrintedVocal || d.completion!=raw::Phase::sealed ||
            d.writer.status!=recording::TakeStatus::published || !d.writer.frames ||
            d.endFrame<=d.firstFrame || d.endFrame-d.firstFrame!=d.writer.frames ||
            (received.rate!=44100 && received.rate!=48000) ||
            d.writer.frames>std::uint64_t(received.rate)*app::maxSelectionSeconds) return {};
        if (!validWav(rawWav,1,received.rate,d.writer.frames,received.rawPcmSha,stop) ||
            !validWav(wetWav,2,received.rate,d.writer.frames,received.wetPcmSha,stop) || stop.stop_requested()) return {};
        return Pair(expected,received.rate,d.firstFrame,d.writer.frames,std::move(rawWav),std::move(wetWav));
    } catch (...) { return {}; }

    // Recheck the current, non-reused host ticket before presenting/adopting
    // an async reply AND on invalidation. No lock or allocation. For actual
    // playback the owning host must stop/drain before releasing the pair.
    [[nodiscard]] bool current(const Ticket& active) const noexcept {
        return active.valid() && active==ticket_ && !raw_.empty() && !wet_.empty();
    }
    struct Timeline { std::uint64_t firstFrame, frames; unsigned rate; };
    [[nodiscard]] std::optional<Timeline> timeline(const Ticket& active) const noexcept {
        if (!current(active)) return {};
        return Timeline{first_,frames_,rate_};
    }
    // Caller supplies the ONE transport's relative frame, irrespective of lane.
    // Raw is mono to both speakers; wet is true stereo (never a fold-down).
    // Reading a frame cannot start playback, seek, modify the take or reveal an
    // anonymous comparison. No implied equal-loudness or audible difference.
    [[nodiscard]] std::optional<StereoFrame> at(const Ticket& active,Lane lane,std::uint64_t frame) const noexcept {
        if (!current(active) || frame>=frames_) return {};
        const auto i=static_cast<std::size_t>(frame);
        switch(lane) {
            case Lane::rawInput: { const float x=sample(raw_,44+3*i); return StereoFrame{x,x}; }
            case Lane::printedVocal: return StereoFrame{sample(wet_,44+6*i),sample(wet_,47+6*i)};
        }
        return {};
    }
private:
    Pair(Ticket s,unsigned rate,std::uint64_t first,std::uint64_t frames,std::vector<char> a,std::vector<char> b)
        : ticket_(s),rate_(rate),first_(first),frames_(frames),raw_(std::move(a)),wet_(std::move(b)) {}
    [[nodiscard]] static bool validWav(std::span<const char> bytes,unsigned channels,unsigned rate,
            std::uint64_t frames,const std::string& expected,std::stop_token stop) {
        const auto n=static_cast<std::size_t>(frames)*channels*3u;
        if (stop.stop_requested() || expected.size()!=64 || bytes.size()!=44+n+(n&1u) ||
            ((n&1u) && bytes.back()!=0)) return false;
        const auto header=recording::pcm24::header(rate,channels,static_cast<std::uint32_t>(n));
        if (!std::equal(header.begin(),header.end(),bytes.begin())) return false;
        recording::recovery::Sha256 hash;
        auto payload=bytes.subspan(44,n);
        while (!payload.empty()) {
            if (stop.stop_requested()) return false;
            const auto chunk=payload.first(std::min<std::size_t>(65536,payload.size()));
            hash.update(chunk); payload=payload.subspan(chunk.size());
        }
        return hash.digest()==expected;
    }
    [[nodiscard]] static float sample(std::span<const char> bytes,std::size_t i) noexcept {
        const auto byte=[&](std::size_t n) {return static_cast<unsigned char>(bytes[i+n]);};
        const int x=int(byte(0))+(int(byte(1))<<8)+(int(byte(2))<<16);
        return static_cast<float>(x>=0x800000?x-0x1000000:x)/8388608.0f;
    }
    Ticket ticket_; unsigned rate_;
    std::uint64_t first_,frames_;
    std::vector<char> raw_,wet_;
};
}
