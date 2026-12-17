#pragma once
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <stop_token>
#include <string>

namespace voxgleam::app {

enum class Mode { analyze, render, audition };
enum class Status { success=0, invalid=2, unsuitable=3, failed=4, cancelled=5 };
// Dry audio is decoded and rendered in memory. Keep the independent room
// input short. The v1 audition reader mirrors the dry bound in viewer.js.
inline constexpr unsigned maxSelectionSeconds=180;
inline constexpr unsigned maxRoomSeconds=30;
struct SampleRange {
    std::uint64_t startFrame{}, frameCount{};
    bool operator==(const SampleRange&) const = default;
};
struct SourceRevision {
    std::uintmax_t fileBytes{};
    std::filesystem::file_time_type lastWrite{};
    unsigned sampleRate{},bits{},format{},channels{};
    std::uint64_t audioOffset{},totalFrames{};
    bool operator==(const SourceRevision&) const = default;
};
struct SourceInfo {
    unsigned sampleRate{},bits{},format{},channels{};
    std::uint64_t totalFrames{};
    SourceRevision revision;
};
struct Request {
    Mode mode=Mode::audition;
    std::filesystem::path input, room, report, output;
    std::string goal="natural";
    std::optional<std::uint32_t> seed;
    std::optional<SampleRange> range;
    std::optional<SourceRevision> expectedRevision;
    std::optional<unsigned> channel; // Zero-based. Explicitly required for stereo.
};
struct Outcome {
    Status status=Status::failed;
    std::string message;
    std::filesystem::path session;
};

namespace detail {
// file_clock::duration::rep is wider than 64 bits on some libc++ builds.
// Preserve every digit, including negative ticks, without narrowing or
// negating the most-negative value. Result remains canonical across releases.
template<class Integer> std::string decimalTick(Integer ticks) {
    const bool negative=ticks<0;
    std::string digits;
    do {
        const int digit=static_cast<int>(ticks%10);
        digits.push_back(static_cast<char>('0'+(digit<0 ? -digit : digit)));
        ticks/=10;
    } while (ticks!=0);
    if (negative) digits.push_back('-');
    std::reverse(digits.begin(),digits.end());
    return digits;
}
inline std::string fileTimeTick(std::filesystem::file_time_type time) {
    return decimalTick(time.time_since_epoch().count());
}
struct Invalid : std::runtime_error { using std::runtime_error::runtime_error; };
struct Cancelled {};
inline void checkpoint(std::stop_token stop) {
    if(stop.stop_requested()) throw Cancelled{};
}
} // namespace detail
} // namespace voxgleam::app
