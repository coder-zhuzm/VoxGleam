#pragma once
// Internal adapter, no device/chooser action. The opt-in desktop uses the
// live Bridge scope; the isolated native worker fixture may use bare Archive.
#if (defined(VOXGLEAM_BUILD_LONG_WET_WORKER_CONTRACT) && VOXGLEAM_BUILD_LONG_WET_WORKER_CONTRACT) || \
    (defined(VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW)
#include "apps/desktop/long_wet_export_job.hpp"
#include "core/recording/long_wet_archive.hpp"
#include "core/recording/mac_capture_bridge.hpp"
#if defined(__APPLE__) || (defined(__linux__) && defined(SYS_renameat2))
namespace desktop::long_wet_export {
namespace native=voxgleam::recording::native_printed_vocal_destination;
#if defined(VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE) && VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE
using Archive=voxgleam::recording::mac_capture::ScopedLongWetArchive;
#else
using Archive=native::LongWetArchive;
#endif
using NativeWorker=Job<Archive,native::LongWetStatus,native::LongWetDestination,
                        voxgleam::recording::mac_capture::Bridge::TransportLease>;
}
#endif
#endif
