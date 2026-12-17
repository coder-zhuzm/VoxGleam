#pragma once

#include "core/recording/mac_native_rate_input.hpp"

#if defined(__APPLE__) && defined(VOXGLEAM_BUILD_MAC_NATIVE_RATE_INPUT_PROBE) && VOXGLEAM_BUILD_MAC_NATIVE_RATE_INPUT_PROBE
#include <AudioUnit/AudioUnit.h>
#include <string_view>

namespace voxgleam::recording::mac_native_rate_input::sdk {
// Owner-side metadata reads only. Never use this to acquire a device,
// choose a default, request permission or create/initialize/start an AU.
// The caller must already own a positively selected input / AU instance.
// nullopt is an unverified reading; no property has a nominal fallback.
[[nodiscard]] std::optional<Route> report(Object selected,std::string_view expectedUid) noexcept;
[[nodiscard]] std::optional<Reading> read(const Selection&,AudioUnit ownerUnit) noexcept;
[[nodiscard]] TickScale hostTickScale() noexcept;
[[nodiscard]] Stamp descriptor(const AudioTimeStamp*,unsigned frames,bool discontinuity) noexcept;
} // namespace voxgleam::recording::mac_native_rate_input::sdk
#endif
