#pragma once
#include "core/recording/windows_input_transport.hpp"
#if defined(_WIN32) && defined(VOXGLEAM_ENABLE_WINDOWS_INPUT_TRANSPORT) && VOXGLEAM_ENABLE_WINDOWS_INPUT_TRANSPORT
#include "core/recording/wasapi_raw_packet_windows.hpp"

namespace voxgleam::recording::windows_input_transport {
struct ClientRelease {
    void operator()(IAudioClient* value) const noexcept {if (value) value->Release();}
};
using ExactClient=std::unique_ptr<IAudioClient,ClientRelease>;

// Called ONLY by the trusted exact capture activation owner with its
// *actual* returned client. Caller transfers the sole audio-client lease;
// no second owner or arbitrary IAudioClient may be passed. Selection,
// capture metadata, permission and apartment remain the same operation.
// Construction does NOT inspect/open/start; no app call site is installed.
[[nodiscard]] std::unique_ptr<Port> adoptAuthorizedClient(ExactClient client,act::Target target,
    AuthorizedIdentity trusted,const std::atomic<wf::Access>& livePermission);

// The reviewed route attaches this once, before the first inspect, to the
// exact concrete Port returned above. No device identifiers or COM pointer
// escape. An unbound port keeps the existing transport contract.
struct ReviewedMixDescriptor {
    unsigned rate{},channels{};
    std::uint32_t channelMask{};
    unsigned bitsPerSample{},bytesPerFrame{}; // only native shared Float32 is admissible
    Id authorizationGeneration{},catalog{},incarnation{};
    friend bool operator==(const ReviewedMixDescriptor&,const ReviewedMixDescriptor&)=default;
};
enum class MixCheckpoint { inspected, initialized };
struct VerifiedMixSnapshot {
    ReviewedMixDescriptor descriptor;
    MixCheckpoint checkpoint{};
};
// Native owner MTA only. controls must outlive this port, including
// quarantine. An owner-thread binding rejection poisons the native port;
// on any false return the caller retires the unstarted owner, not legacy.
[[nodiscard]] bool bindExpectedMix(Port&,const ReviewedMixDescriptor&,const Control& controls) noexcept;
// Metadata only: no re-read, no authorization grant and no audio I/O.
// Before Prepare this is the last observed descriptor, not an OS lock.
[[nodiscard]] std::optional<ReviewedMixDescriptor> reviewedMixAfterInspect(const Port&) noexcept;
[[nodiscard]] std::optional<VerifiedMixSnapshot> verifiedMixSnapshot(const Port&) noexcept;
}
#endif
