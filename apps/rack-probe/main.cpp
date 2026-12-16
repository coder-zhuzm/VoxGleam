#include "../../core/rack/endpoint_inventory.hpp"
#include <cstdio>

int main() {
    const auto value=voxgleam::rack::readEndpointInventory();
    if (value.status!=voxgleam::rack::InventoryStatus::ok) {
        std::fprintf(stderr,"Windows rack inventory failed (%s, HRESULT 0x%08lX)\n",
                     value.errorPhase?value.errorPhase:"unavailable",
                     static_cast<unsigned long>(value.errorCode));
        return 1;
    }
    std::printf("PASS native endpoint inventory: %zu capture, %zu playback, %zu same-container candidates; no audio stream opened\n",
                value.captureCount,value.playbackCount,value.candidatePairs);
}
