#pragma once

#if defined(_WIN32) && defined(VOXGLEAM_ENABLE_WASAPI_SILENT_PROBE)
#include "core/rack/async_clock_bridge.hpp"
#include "core/rack/wasapi_preflight.hpp"

namespace voxgleam::rack::wasapi {
enum class ProbeConsent { absent, visibleCaptureAndSilentRender };
enum class ProbeEnd {
    notAuthorized, invalidRequest, anotherProbe, closeUnconfirmed,
    cancelled, inspectionRejected, staleSelection, nativeFault,
    invalidClock, invalidPacket, fifoFault, noBridgedBlocks, elapsed
};
enum class ProbeClose { noStreamAcquired, closedAndDrained, unconfirmed };
struct ProbeRequest {
    ProbeConsent consent{ProbeConsent::absent};
    unsigned rate{}, period{}, captureChannel{};
    unsigned durationMs{}; // 100 to 5000 ms after Start, never a background service
};
struct ProbeReport {
    ProbeEnd end{ProbeEnd::notAuthorized};
    ProbeClose close{ProbeClose::noStreamAcquired};
    InspectStatus inspection{InspectStatus::notRequested};
    std::uint32_t failureCode{}, closeCode{}; // HRESULTs, never device IDs or text
    async_clock::Metrics bridge{};
    std::uint64_t silentFramesSubmitted{};
    static constexpr Clock clock=Clock::unknown; // observation is not a clock proof
    // No writable endpoints, PCM, routing ticket or live/monitor status.
};

// Debug-owner entry only. Build with a recent Windows SDK, ole32/uuid, the
// endpoint catalog and inspection implementations, and the explicit feature
// macro above. No target includes this source by default. A dedicated MTA
// worker calls this blocking function with a freshly confirmed selection from
// the provided CatalogSession, a usable cancellation token, and explicit
// microphone + SILENT render authorization for the duration. No callbacks or
// handles outlive the call. This doesn't request system microphone permission;
// respect any OS refusal. No render path can submit audio other than silence.
[[nodiscard]] ProbeReport runAuthorizedSilentProbe(const PairChoice&,const CatalogSession&,
    ProbeRequest,std::stop_token) noexcept;
}
#endif
