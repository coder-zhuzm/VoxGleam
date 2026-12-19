// SPDX-License-Identifier: MIT
// Apple SDK compile-only probe: no main, no linking or execution required.
#if !defined(__APPLE__) || !defined(VOXGLEAM_ENABLE_MAC_TIMELINE_NATIVE_OUTPUT_SEAM) || !VOXGLEAM_ENABLE_MAC_TIMELINE_NATIVE_OUTPUT_SEAM
#error "Use the macOS SDK and VOXGLEAM_ENABLE_MAC_TIMELINE_NATIVE_OUTPUT_SEAM=1 for this compile-only probe"
#endif
#include "apps/desktop/timeline_mac_coreaudio_sdk.hpp"
template class voxgleam::desktop::timeline_mac_output_boundary::Unit<
    voxgleam::desktop::timeline_mac_output_boundary::CoreAudioSdk>;
