#pragma once
#include "startup_guard.hpp"
#include <optional>
#include <utility>

namespace voxgleam::desktop::singleton {

// The frozen Mac Audio Lab CMake profile only sets both markers after
// validating its separate bundle identity and SDK. Windows WASAPI compile
// fixtures cannot alter the desktop scope. No runtime text/path chooses it.
#if defined(VOXGLEAM_ENABLE_MAC_LIVE_RACK) && VOXGLEAM_ENABLE_MAC_LIVE_RACK
 #if !defined(VOXGLEAM_MAC_COREAUDIO_SDK_GATE) || !VOXGLEAM_MAC_COREAUDIO_SDK_GATE
  #error VOXGLEAM_ENABLE_MAC_LIVE_RACK requires the verified CoreAudio build identity
 #endif
inline constexpr Scope desktopScope=Scope::audioLab;
#else
inline constexpr Scope desktopScope=Scope::production;
#endif

inline constexpr const char* desktopTitle=desktopScope==Scope::audioLab
    ? "VoxGleam Audio Lab" : "VoxGleam";
inline constexpr int existingUnreachableExit=21;
inline constexpr int startupUnavailableExit=22;

[[nodiscard]] constexpr int refusedExit(Claim result) noexcept {
    switch(result) {
        case Claim::existingNotified: return 0;
        case Claim::existingUnreachable: return existingUnreachableExit;
        default: return startupUnavailableExit; // unavailable or unrecognized
    }
}

// The continuation is the ONLY owner of argv, framework startup or UI.
// Construction of a guard may fail, including PImpl allocation; never run
// the app as fallback. Keep the guard on this outer stack until the entire
// primary continuation (including its shutdown and destruction) returns.
template<class Guard=LaunchGuard,class Primary>
int guardedMain(Scope scope,Primary&& startPrimary) {
    std::optional<Guard> guard;
    try {
        guard.emplace();
    } catch (...) {
        return startupUnavailableExit;
    }
    const auto claim=guard->claim(scope);
    if(claim!=Claim::primary) return refusedExit(claim);
    return std::forward<Primary>(startPrimary)();
}

} // namespace voxgleam::desktop::singleton
