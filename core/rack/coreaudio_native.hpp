#pragma once
#include "core/rack/coreaudio_duplex.hpp"

#ifdef __APPLE__
namespace voxgleam::rack::core_audio {
// Call only on one serialized non-realtime owner, not either HAL queue.
// Creating/destroying an idle monitor makes no device calls. An app must not
// call connect() from startup/restore/refresh. Neither this adapter nor the
// standalone build/link smoke target requests system permission.
class MacDuplexMonitor {
public:
    virtual ~MacDuplexMonitor()=default;
    [[nodiscard]] virtual Id connect(const DuplexCandidate&,unsigned physicalMonoSlot,
        bool visiblyUserConfirmed,Monitoring,DuplexMonitor::Time) noexcept=0;
    [[nodiscard]] virtual StreamState service(DuplexMonitor::Time) noexcept=0;
    [[nodiscard]] virtual bool publish(Id,CallbackControls) noexcept=0;
    [[nodiscard]] virtual StreamState stop() noexcept=0;
    [[nodiscard]] virtual StreamState state() const noexcept=0;
    [[nodiscard]] virtual std::optional<DuplexMonitor::Time> callbackEvidenceNotBefore() const noexcept=0;
    [[nodiscard]] virtual CoreAudioBackingPort& backingPort() noexcept=0;
};
[[nodiscard]] std::unique_ptr<MacDuplexMonitor> makeMacDuplexMonitor() noexcept;
}
#endif
