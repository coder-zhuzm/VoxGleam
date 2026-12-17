#pragma once
#include "core/recording/windows_input_handoff.hpp"
#if defined(_WIN32) && defined(VOXGLEAM_ENABLE_WINDOWS_CAPTURE_HANDOFF) && VOXGLEAM_ENABLE_WINDOWS_CAPTURE_HANDOFF
#include "core/recording/windows_input_transport_windows.hpp"
#if !defined(VOXGLEAM_ENABLE_WINDOWS_INPUT_TRANSPORT) || !VOXGLEAM_ENABLE_WINDOWS_INPUT_TRANSPORT
#error Optional capture handoff requires the separate default-off input transport
#endif

namespace voxgleam::recording::windows_input_handoff {
// Explicit candidate setup only: holds the process MTA alive while an
// activation/transport owner exists, without enumerating or opening audio.
[[nodiscard]] std::shared_ptr<CookieOwner> systemCookieOwner();
// Submits the exact DeviceInformation interface once, from that explicit
// authorization action on the app's foreground STA. Never run as a probe.
[[nodiscard]] bool requestExactAuthorization(std::shared_ptr<Broker>,Id) noexcept;

struct InputForStart {
    std::shared_ptr<Broker> issuer;
    Lease proof; // lifetime deliberately exceeds port's reference to permission
    std::unique_ptr<in::Port> port;
};
// Worker must already own an MTA for the entire lifetime of port. The Start
// action must be separate from authorization; this never initializes audio.
[[nodiscard]] std::optional<InputForStart> takeForExplicitStart(std::shared_ptr<Broker>,Id,bool explicitStart) noexcept;

#if defined(VOXGLEAM_ENABLE_WINDOWS_CAPTURE_REVIEW_LOAN) && VOXGLEAM_ENABLE_WINDOWS_CAPTURE_REVIEW_LOAN
#if !defined(VOXGLEAM_ENABLE_WINDOWS_CAPTURE_FORMAT_PROBE) || !VOXGLEAM_ENABLE_WINDOWS_CAPTURE_FORMAT_PROBE
#error Optional retained review requires the default-off capture format reader
#endif
// Call from one already-entered, long-lived MTA worker, on each named
// explicit UI action. UI forwards Broker.cancel when the view, device or
// live policy is lost. Format metadata is the only thing returned to UI;
// no COM proxy is stored there or kept between these two separate calls.
[[nodiscard]] std::optional<FormatReview> reviewExactInputFormat(std::shared_ptr<Broker>,Id,ReviewAction) noexcept;
[[nodiscard]] std::optional<InputForStart> takeReviewedInputForStart(std::shared_ptr<Broker>,Id,
    ReviewAction,Id reviewGesture,std::optional<unsigned> explicitChannel) noexcept;
#endif
}
#endif
