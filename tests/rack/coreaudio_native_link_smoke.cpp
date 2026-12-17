// SDK link check. Never connects, enumerates, or modifies a device.
#include "core/rack/coreaudio_native.hpp"
int main() {
    const auto monitor=voxgleam::rack::core_audio::makeMacDuplexMonitor();
    return monitor && monitor->state()==voxgleam::rack::StreamState::idle &&
        !monitor->callbackEvidenceNotBefore()?0:1;
}
