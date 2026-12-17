#pragma once
#include "core/recording/windows_capture_format_probe.hpp"
#if defined(_WIN32) && defined(VOXGLEAM_ENABLE_WINDOWS_CAPTURE_FORMAT_PROBE) && VOXGLEAM_ENABLE_WINDOWS_CAPTURE_FORMAT_PROBE
#include "core/rack/wasapi_format_windows.hpp"

namespace voxgleam::recording::windows_capture_format {
// No implementation is installed in the app. Existing handoff does not
// expose a retained pre-Record client. A future authority must keep the
// original *exact* client alive for the lifetime of this native port on
// its owner MTA, and must invalidate the state on release or initialization.
struct RetainedOwner {
    virtual ~RetainedOwner()=default;
    [[nodiscard]] virtual Current inspectBinding() const noexcept=0;
    // Only borrowed; no AddRef, Release, QueryInterface or GIT lookup here.
    [[nodiscard]] virtual IAudioClient* exactUninitializedClient() const noexcept=0;
};
// Call on the same already-entered MTA that owns the client, and keep it
// alive while this Port is used. Does not initialize COM or touch audio.
[[nodiscard]] std::unique_ptr<Port> makeWindowsFormatReader(RetainedOwner&);
}
#endif
