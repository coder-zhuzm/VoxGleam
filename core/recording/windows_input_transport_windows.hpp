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
}
#endif
