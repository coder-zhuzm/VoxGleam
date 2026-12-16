#pragma once

#if defined(_WIN32) && defined(VOXGLEAM_ENABLE_WASAPI_MONITOR_LAB) && \
    defined(VOXGLEAM_ENABLE_WASAPI_SILENT_PROBE) && defined(VOXGLEAM_ENABLE_WASAPI_RENDER_SHADOW)
#include "core/rack/wasapi_render_owner.hpp"
#include "core/rack/wasapi_silent_probe.hpp"
#include <mutex>

namespace voxgleam::rack::wasapi {
namespace backing { class Lane; }
enum class LabConsent { absent, currentHeadphonesCaptureAndSoftwareMonitor };
struct LabRequest {
    LabConsent consent{LabConsent::absent};
    bool windowsCaptureAllowed{}, hardwareDirectMonitoringOff{};
    unsigned rate{}, period{}, captureChannel{}, durationMs{}; // 2500–10000 ms
};
struct LabReport {
    ProbeReport native;
    candidate::Report witness;
    // Frames handed to WASAPI without SILENT, not evidence of audibility.
    std::uint64_t nonSilentFramesSubmitted{};
    [[nodiscard]] bool stopConfirmed() const noexcept {
        return native.close==ProbeClose::closedAndDrained;
    }
};

// Lab only; never compile this into shipping/default targets. Owns a
// private one-shot catalog scope. Keep this instance alive until run() and
// requestStop() have both returned. candidates()/run() are dedicated MTA
// worker operations, not startup/UI/restore. No streaming or recording.
class MonitorLab final {
public:
    MonitorLab()=default;
    MonitorLab(const MonitorLab&)=delete;
    MonitorLab& operator=(const MonitorLab&)=delete;
    [[nodiscard]] CatalogRead candidates() noexcept;
    [[nodiscard]] LabReport run(const PairChoice&,LabRequest) noexcept;
    // Optional explicitly selected WAV prepared off the native worker. This
    // overload does not Play; the controller must acquire and consume a
    // separate review from the bound lane after the first qualified block.
    [[nodiscard]] LabReport run(const PairChoice&,LabRequest,std::shared_ptr<backing::Lane>) noexcept;
    // Caller posts on a control worker; may wait for the one in-flight
    // native ReleaseBuffer. Not a drain receipt. Only run() reports that.
    void requestStop() noexcept;

private:
    CatalogSession scope_;
    std::stop_source stop_;
    std::mutex submit_;
    std::atomic_bool used_{false};
};
}
#endif
