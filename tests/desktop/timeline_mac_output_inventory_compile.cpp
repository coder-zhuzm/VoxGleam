// SPDX-License-Identifier: MIT
// Apple SDK syntax probe only. No program entry, query or native invocation.
#if !defined(__APPLE__) || !defined(VOXGLEAM_ENABLE_MAC_TIMELINE_NATIVE_OUTPUT_SEAM) || !VOXGLEAM_ENABLE_MAC_TIMELINE_NATIVE_OUTPUT_SEAM
#error "Use the macOS SDK and VOXGLEAM_ENABLE_MAC_TIMELINE_NATIVE_OUTPUT_SEAM=1 for this compile-only probe"
#endif
#include "apps/desktop/timeline_mac_output_inventory.hpp"
static_assert(std::is_same_v<decltype(&voxgleam::desktop::timeline_mac_output_graph::nativeOutputInventory),
    voxgleam::rack::mac_endpoints::Snapshot(*)(std::stop_token) noexcept>);
