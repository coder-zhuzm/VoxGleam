#pragma once

#include "core/rack/wasapi_catalog.hpp"
#include "core/rack/stream_plan.hpp"
#include <bit>

namespace voxgleam::rack::wasapi {

// Inspection is separate from capture/monitor consent. No handles, native IDs
// or start capability escape this operation. Do not persist these snapshots.
enum class InspectConsent { unknown, inspectSelectedPair };
struct InspectRequest {
    InspectConsent consent{InspectConsent::unknown};
    unsigned rate{},frames{},monoChannel{};
};
enum class InspectStatus {
    notRequested, invalidRequest, cancelled, staleSelection, serviceFailure,
    client3Unavailable, denied, busy, disconnected, unsupportedFormat,
    unsupportedChannel, rateMismatch, periodMismatch, invalidPeriod,
    observationChanged, clockUnverified
};
struct EngineSnapshot {
    unsigned rate{}, channels{}, channelMask{}, frames{};
    unsigned defaultFrames{}, fundamental{}, minimum{}, maximum{};
    bool operator==(const EngineSnapshot&) const = default;
};
struct InspectedPair { EngineSnapshot capture,playback; };
struct Inspection {
    InspectStatus status{InspectStatus::notRequested};
    std::optional<Flow> faultFlow{};
    std::uint32_t nativeCode{}; // HRESULT only, no COM text or endpoint identity
    std::optional<InspectedPair> pair{};
    static constexpr Clock clock=Clock::unknown;
    [[nodiscard]] constexpr bool mayStart() const noexcept { return false; }
};

namespace inspect_detail {
using Status=InspectStatus;
struct BindingRead {
    std::optional<MetadataBinding> binding;
    Status failure{Status::staleSelection};
    std::uint32_t code{};
};
struct SnapshotRead {
    std::optional<EngineSnapshot> value;
    Status failure{Status::serviceFailure};
    std::uint32_t code{};
};

constexpr bool validRequest(InspectRequest req) noexcept {
    return (req.rate==44100 || req.rate==48000) && (req.frames==128 || req.frames==256)
        && req.monoChannel<32;
}
// Only the same unmodified, directly representable engine format is eligible
// for reporting. An observed period is not a negotiated stream block length.
constexpr std::optional<Status> check(const EngineSnapshot& s, Flow flow,InspectRequest req) noexcept {
    if (s.rate!=req.rate) return Status::rateMismatch;
    if (s.channels==0 || s.channels>32 ||
        (flow==Flow::capture && s.channels<=req.monoChannel) ||
        (flow==Flow::playback && (s.channels!=2 || s.channelMask!=3u)) ||
        static_cast<unsigned>(std::popcount(s.channelMask))!=s.channels ||
        (s.channelMask&~0x3ffffu)) return Status::unsupportedChannel;
    if (s.fundamental==0 || s.minimum==0 ||
        s.defaultFrames<s.minimum || s.defaultFrames>s.maximum ||
        s.frames<s.minimum || s.frames>s.maximum ||
        s.frames%s.fundamental || s.defaultFrames%s.fundamental) return Status::invalidPeriod;
    if (req.frames!=s.frames || req.frames<s.minimum || req.frames>s.maximum ||
        req.frames%s.fundamental) return Status::periodMismatch;
    return {};
}

// Owner worker only, never an audio callback. Each port read must acquire the
// exact IMMDevice and release all references and format allocations on exit.
// Check the lease between reads. Re-read both devices and the whole catalog;
// these checks reduce stale diagnostics, never establish synchronous clocks.
template<class Port>
[[nodiscard]] Inspection inspect(Port& port,const PairChoice& selected,
                                 InspectRequest req,std::stop_token stop={}) noexcept {
    if (stop.stop_requested()) return {Status::cancelled};
    if (req.consent!=InspectConsent::inspectSelectedPair) return {};
    if (!validRequest(req)) return {Status::invalidRequest};
    try {
        const auto before=port.resolve(selected,stop);
        if (stop.stop_requested()) return {Status::cancelled};
        if (!before.binding) return {before.failure,{},before.code};
        const auto active=[&]() {
            return !before.binding->captureIdForNativeBinding().empty() &&
                   !before.binding->playbackIdForNativeBinding().empty();
        };
        InspectedPair pair{};
        for (int pass=0;pass<2;++pass) {
            for (auto flow:{Flow::capture,Flow::playback}) {
                if (stop.stop_requested()) return {Status::cancelled};
                const auto id=flow==Flow::capture ? before.binding->captureIdForNativeBinding()
                                                 : before.binding->playbackIdForNativeBinding();
                if (id.empty() || !active()) return {Status::staleSelection};
                const auto snapshot=port.read(*before.binding,flow,stop);
                if (stop.stop_requested()) return {Status::cancelled};
                if (!active()) return {Status::staleSelection};
                if (!snapshot.value) return {snapshot.failure,flow,snapshot.code};
                auto& value=flow==Flow::capture ? pair.capture : pair.playback;
                if (pass && value!=*snapshot.value) return {Status::observationChanged,flow};
                value=*snapshot.value;
            }
        }
        const auto after=port.resolve(selected,stop);
        if (stop.stop_requested()) return {Status::cancelled};
        if (!after.binding) return {after.failure,{},after.code};
        if (!active() || after.binding->captureIdForNativeBinding()!=before.binding->captureIdForNativeBinding()
            || after.binding->playbackIdForNativeBinding()!=before.binding->playbackIdForNativeBinding())
            return {Status::staleSelection};
        for (auto flow:{Flow::capture,Flow::playback}) {
            if (auto reason=check(flow==Flow::capture ? pair.capture : pair.playback,flow,req))
                return {*reason,flow,0,pair};
        }
        // Shared engine period, matching endpoint groups, and even matching
        // nominal IAudioClock frequencies do not demonstrate synchrony.
        return {Status::clockUnverified,{},0,pair};
    } catch (...) {
        return {stop.stop_requested()?Status::cancelled:Status::serviceFailure};
    }
}
} // namespace inspect_detail

#ifdef _WIN32
// Call explicitly on a serialized MTA worker. Never on a device callback, UI
// thread, project restore or automatic enumeration. Requires Windows 10+ SDK.
[[nodiscard]] Inspection inspectSharedPair(const PairChoice& selected,
    InspectRequest request,CatalogSession::Lease lease={},std::stop_token stop={}) noexcept;
#endif
} // namespace voxgleam::rack::wasapi
