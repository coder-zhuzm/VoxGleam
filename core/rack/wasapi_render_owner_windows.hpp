#pragma once

#if defined(_WIN32) && defined(VOXGLEAM_ENABLE_WASAPI_RENDER_SHADOW)
#include "core/rack/wasapi_render_owner.hpp"
#include "core/rack/wasapi_format_windows.hpp"

namespace voxgleam::rack::wasapi::candidate::windows {

// Only for an explicitly wired native diagnostic owner; never define this
// macro in shipping targets. No endpoint is opened by this interface.
// Exactly selected capture/render endpoints and IAudioClient3 must belong to
// the same, serialized owner and each service must come from its proved leg.
struct LegClient {
    IMMDevice& device;
    IAudioClient3& client;
};
struct Authorizations {
    Approval approval{Approval::absent};
    bool capturePrivacyGranted{};
    bool hardwareDirectMonitoringOff{};
};
struct LegRead {
    std::wstring exact;
    Flow flow{};
    EngineSnapshot snapshot;
    NativeHealth health{NativeHealth::unknown};
    [[nodiscard]] Leg observe() const noexcept { return {exact,flow,snapshot,health}; }
};
struct PairRead {
    LegRead capture,playback;
    Authorizations review;
    [[nodiscard]] Observation observe() const noexcept {
        return {capture.observe(),playback.observe(),review.approval,
                review.capturePrivacyGranted,review.hardwareDirectMonitoringOff};
    }
};

// Read-only snapshots of already validated client-owned legs. Does not
// activate, initialize, select from defaults, start, or change any device.
[[nodiscard]] PairRead readCurrent(LegClient capture,LegClient render,
                                  const Inspection& prior,Authorizations current) noexcept;

// Diagnostic timing witness. committed is the exact client-local count
// since Reset/initialization, including only successful ReleaseBuffer calls
// and silent prefill. It is never a callback estimate. Call before GetBuffer
// on the same owner that obtained this clock service from the exact client.
[[nodiscard]] PlayTime readPlayClock(IAudioClient3&,IAudioClock&,const EngineSnapshot&,
                                     std::uint64_t committed) noexcept;

// Remain explicitly disabled until both platforms are sealed and tested.
// A borrowed render service cannot prove identity or safe real-time delivery
// on its own, so native PCM is never published, even when the Owner would
// admit the shadow candidate. For safety this implementation accepts only
// an already acquired render buffer (same worker GetBuffer/ReleaseBuffer).
[[nodiscard]] HRESULT releaseReservedSilence(IAudioRenderClient&,UINT32 frames,Owner&,
    Ticket,LegClient capture,LegClient render,const Inspection&,Authorizations) noexcept;

[[nodiscard]] bool attachShadowOwner(Owner&,Epoch,const PairChoice&,const CatalogSession&,
    const Inspection&,LegClient capture,LegClient render,Authorizations,Policy,std::stop_token) noexcept;
}
#endif
