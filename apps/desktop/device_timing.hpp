#pragma once
#include <chrono>
#include <cstdint>
#include <optional>

namespace desktop::device_timing {
using Clock=std::chrono::steady_clock;
using Time=Clock::time_point;
enum class Source { none, coreAudioCatalog, coreAudioVerifiedBlock, wasapiSharedPeriod };
struct Observation {
    Source source{};
    unsigned rate{},frames{};
    std::uint64_t revision{};
    std::optional<Time> readNotBefore;
};
struct Estimate {
    Source source;
    unsigned rate,frames;
    double milliseconds;
};
inline constexpr auto metadataAge=std::chrono::seconds(30);
inline constexpr auto callbackAge=std::chrono::seconds(1);

[[nodiscard]] constexpr bool expired(Time seen,Time now,std::chrono::seconds cap) noexcept {
    return cap<=std::chrono::seconds::zero() ||
           (seen<=Time::max()-cap && now>=seen+cap);
}

// One buffer/block/engine period only. Never sum directions, include safety
// offsets/converters, infer round trips, or describe an acoustic measurement.
[[nodiscard]] constexpr std::optional<Estimate> estimate(const Observation& seen,
        std::uint64_t currentRevision,Time now) noexcept {
    if (!currentRevision || currentRevision!=seen.revision || !seen.readNotBefore ||
        now<*seen.readNotBefore ||
        (seen.rate!=44100 && seen.rate!=48000) ||
        (seen.frames!=128 && seen.frames!=256)) return {};
    const auto maxAge=seen.source==Source::coreAudioVerifiedBlock?callbackAge:
        (seen.source==Source::coreAudioCatalog || seen.source==Source::wasapiSharedPeriod)?metadataAge:
        std::chrono::seconds::zero();
    if (expired(*seen.readNotBefore,now,maxAge)) return {};
    return Estimate{seen.source,seen.rate,seen.frames,1000.0*seen.frames/seen.rate};
}
}
