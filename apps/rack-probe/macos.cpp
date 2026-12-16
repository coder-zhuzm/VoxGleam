#include "../../core/rack/endpoint_inventory.hpp"
#include <cstdio>

int main() {
    const auto result=voxgleam::rack::readEndpointInventory();
    if (result.status!=voxgleam::rack::InventoryStatus::ok) {
        std::fprintf(stderr,"macOS rack inventory failed (%s, code %u)\n",
                     result.errorPhase?result.errorPhase:"unavailable",result.errorCode);
        return 1;
    }
    std::printf("PASS read-only Core Audio inventory: %zu capture, %zu playback, %zu duplex device candidates; no stream opened\n",
                result.captureCount,result.playbackCount,result.candidatePairs);
}
