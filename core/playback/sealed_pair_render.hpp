#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>

namespace voxgleam::playback {

enum class PairBlockStatus {
    rendered, paused, endOfTake, unavailable, rateMismatch, invalidCursor, invalidOutput
};
struct PairBlockResult {
    PairBlockStatus status;
    std::size_t renderedFrames{};
    // The host MUST drop invalid output, even though bounded valid
    // lanes were cleared. Oversize views are never written.
    [[nodiscard]] bool canSubmit() const noexcept { return status!=PairBlockStatus::invalidOutput; }
};

// One cursor per immutable take, never per lane. The serialized render
// owner is its only writer until the output lease has positively drained.
struct PairCursor { std::uint64_t nextFrame{}; };
struct PairPlayRequest {
    bool playing{}; // Must come from explicit user Play, never from source adoption.
    std::optional<std::uint64_t> seek; // Exact relative frame; applies at this block boundary.
};

// Synchronous, bounded, no allocations or device/file operations. The
// owning host holds one verified immutable pair and its ticket until its
// native output actually drains. Capture its current exact route, play
// intent and lane outside this routine; recheck native lease before
// submission. A route opening, lane change or paused render cannot play.
// Pair exposes timeline(ticket) and at(ticket,lane,relativeFrame), both
// noexcept, bounded and read-only. Pair is responsible for typed/verified
// stem provenance, mono RAW duplication and true stereo Wet frame values.
template<class Pair,class Ticket,class Lane>
[[nodiscard]] PairBlockResult renderSealedPair(const Pair& pair,const Ticket& ticket,Lane lane,
        PairPlayRequest request,unsigned outputRate,PairCursor& cursor,
        std::span<float> left,std::span<float> right) noexcept {
    static_assert(noexcept(pair.timeline(ticket)) && noexcept(pair.at(ticket,lane,std::uint64_t{})),
                  "sealed pair reads must be noexcept");
    constexpr std::size_t maxCallbackFrames=32768;
    const std::less<const float*> before;
    if(left.empty() || left.size()!=right.size() || left.size()>maxCallbackFrames ||
       (before(left.data(),right.data()+right.size()) &&
        before(right.data(),left.data()+left.size()))) {
        if(left.size()<=maxCallbackFrames) std::ranges::fill(left,0.f);
        if(right.size()<=maxCallbackFrames) std::ranges::fill(right,0.f);
        return {PairBlockStatus::invalidOutput};
    }
    const auto silence=[&](PairBlockStatus status) noexcept {
        std::ranges::fill(left,0.f);
        std::ranges::fill(right,0.f);
        return PairBlockResult{status};
    };
    const auto timeline=pair.timeline(ticket);
    if(!timeline || !timeline->frames) return silence(PairBlockStatus::unavailable);
    if(!outputRate || outputRate!=timeline->rate) return silence(PairBlockStatus::rateMismatch);
    const auto start=request.seek.value_or(cursor.nextFrame);
    if(start>timeline->frames) return silence(PairBlockStatus::invalidCursor);
    if(!request.playing) {
        cursor.nextFrame=start;
        return silence(PairBlockStatus::paused);
    }
    const auto count=static_cast<std::size_t>(std::min<std::uint64_t>(
        left.size(),timeline->frames-start));
    for(std::size_t i=0;i<count;++i) {
        const auto frame=pair.at(ticket,lane,start+i);
        if(!frame || !std::isfinite(frame->left) || !std::isfinite(frame->right))
            return silence(PairBlockStatus::unavailable);
        left[i]=frame->left;
        right[i]=frame->right;
    }
    std::ranges::fill(left.subspan(count),0.f);
    std::ranges::fill(right.subspan(count),0.f);
    cursor.nextFrame=start+count;
    return {cursor.nextFrame==timeline->frames?PairBlockStatus::endOfTake:PairBlockStatus::rendered,count};
}
}
