#pragma once
#include "core/recording/stem_take.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <stop_token>
#include <utility>
#include <vector>

namespace voxgleam::app::vocal_mix {

struct Audio {
    unsigned sampleRate{};
    std::span<const float> left, right;
};

// Mix one trusted, complete post-FX vocal. This is a typed worker contract,
// not provenance evidence: the caller must supply the exact selected sealed
// Wet, never RAW, a backing bus, a dry+wet blend or a previously mixed export.
// All inputs are immutable and remain alive through the synchronous worker.
struct PrintedVocal { Audio audio; std::uint64_t startFrame{}; };
// An empty right span means mono backing, copied to both sides unchanged.
struct Backing { Audio audio; std::uint64_t startFrame{}; };
struct Gains { double vocal=1., backing=1.; }; // Explicit linear attenuation [0,1].

enum class Status {
    ready, invalidSource, unsupportedRate, rateMismatch, invalidGain, invalidTimeline,
    nonFinite, wouldClip, cancelled, storageUnavailable
};
struct Rendered {
    Status status{Status::invalidSource};
    // Frame origin of this WAV in the requested common project timeline.
    std::uint64_t startFrame{}, frames{};
    // Pre-quantization sample peak only, not true peak or loudness.
    double samplePeak{};
    std::vector<char> wav; // Canonical interleaved stereo PCM24, only on ready.
};

namespace detail {
constexpr unsigned channels=2;
constexpr unsigned stride=channels*3;
constexpr double pcmScale=8388608.;
constexpr double positiveMax=(pcmScale-1.)/pcmScale;
constexpr std::size_t checkEvery=8192;
static_assert(48000ull*maxSelectionSeconds*stride<=std::numeric_limits<std::uint32_t>::max()-36u);

[[nodiscard]] inline bool supported(unsigned rate) noexcept { return rate==44100 || rate==48000; }
[[nodiscard]] inline bool finiteGain(double gain) noexcept {
    return std::isfinite(gain) && gain>=0. && gain<=1.;
}
[[nodiscard]] inline bool shape(const Audio& a,bool monoAllowed) noexcept {
    return !a.left.empty() && (a.right.size()==a.left.size() || (monoAllowed && a.right.empty()));
}
[[nodiscard]] inline bool endFits(const Audio& a,std::uint64_t start) noexcept {
    return a.left.size()<=std::numeric_limits<std::uint64_t>::max()-start;
}
[[nodiscard]] inline std::array<double,channels> contribution(const Audio& a,
        std::uint64_t start,std::uint64_t frame,double gain) noexcept {
    if(frame<start || frame-start>=a.left.size()) return {};
    const auto i=static_cast<std::size_t>(frame-start);
    const auto left=double(a.left[i])*gain;
    return {left,a.right.empty()?left:double(a.right[i])*gain};
}
inline void pack(char* out,double v) noexcept {
    const auto code=static_cast<std::uint32_t>(std::lround(v*pcmScale));
    for(unsigned i=0;i<3;++i) out[i]=static_cast<char>((code>>(8*i))&255u);
}
}

// In-memory worker render only, up to the existing preview limit. Both
// starts are exact frames on one project timeline. Export the union with
// silence outside a stem's range; no loop, resampling or source truncation.
// No hidden level matching, limiting, normalization, dithering or files.
// Any sample outside the exact signed PCM24 range blocks the whole mix;
// reduce one or both explicit gains to retry. This is not a mastering or
// true-peak check. An eventual save needs separate verified no-replace I/O.
[[nodiscard]] inline Rendered render(const PrintedVocal& vocal,std::optional<Backing> backing={},
        Gains gains={},std::stop_token stop={}) noexcept {
    const auto rejected=[](Status s) noexcept { return Rendered{s,0,0,0.,{}}; };
    if(stop.stop_requested()) return rejected(Status::cancelled);
    const auto& voice=vocal.audio;
    if(!detail::shape(voice,false) || (backing && !detail::shape(backing->audio,true)))
        return rejected(Status::invalidSource);
    if(!detail::supported(voice.sampleRate) || (backing && !detail::supported(backing->audio.sampleRate)))
        return rejected(Status::unsupportedRate);
    if(backing && backing->audio.sampleRate!=voice.sampleRate) return rejected(Status::rateMismatch);
    if(!detail::finiteGain(gains.vocal) || !detail::finiteGain(gains.backing))
        return rejected(Status::invalidGain);
    if(!detail::endFits(voice,vocal.startFrame) ||
       (backing && !detail::endFits(backing->audio,backing->startFrame)))
        return rejected(Status::invalidTimeline);
    const auto voiceEnd=vocal.startFrame+voice.left.size();
    const auto start=backing?std::min(vocal.startFrame,backing->startFrame):vocal.startFrame;
    const auto end=backing?std::max(voiceEnd,backing->startFrame+backing->audio.left.size()):voiceEnd;
    const auto frames=end-start;
    if(frames>std::uint64_t(voice.sampleRate)*maxSelectionSeconds) return rejected(Status::invalidTimeline);
    const auto mixed=[&](std::uint64_t frame) noexcept {
        auto pair=detail::contribution(voice,vocal.startFrame,frame,gains.vocal);
        if(backing) {
            const auto bed=detail::contribution(backing->audio,backing->startFrame,frame,gains.backing);
            for(unsigned c=0;c<detail::channels;++c) pair[c]+=bed[c];
        }
        return pair;
    };
    double peak=0.;
    bool clips=false;
    for(std::uint64_t i=0;i<frames;++i) {
        if(i%detail::checkEvery==0 && stop.stop_requested()) return rejected(Status::cancelled);
        for(const auto sample:mixed(start+i)) {
            if(!std::isfinite(sample)) return rejected(Status::nonFinite);
            peak=std::max(peak,std::abs(sample));
            clips=clips || sample < -1. || sample > detail::positiveMax;
        }
    }
    if(stop.stop_requested()) return rejected(Status::cancelled);
    if(clips) return {Status::wouldClip,start,frames,peak,{}};
    try {
        const auto bytes=static_cast<std::uint32_t>(frames*detail::stride);
        const auto header=recording::pcm24::header(voice.sampleRate,detail::channels,bytes);
        std::vector<char> wav(header.size()+bytes);
        std::copy(header.begin(),header.end(),wav.begin());
        for(std::uint64_t i=0;i<frames;++i) {
            if(i%detail::checkEvery==0 && stop.stop_requested()) return rejected(Status::cancelled);
            const auto pair=mixed(start+i);
            auto* packed=wav.data()+header.size()+i*detail::stride;
            for(unsigned c=0;c<detail::channels;++c) detail::pack(packed+3*c,pair[c]);
        }
        if(stop.stop_requested()) return rejected(Status::cancelled);
        return {Status::ready,start,frames,peak,std::move(wav)};
    } catch(...) { return rejected(Status::storageUnavailable); }
}

}
