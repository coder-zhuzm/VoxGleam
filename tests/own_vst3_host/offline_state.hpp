#pragma once
#include "core/rack/scene.hpp"
#include <algorithm>
#include <span>

namespace voxgleam::lab {

// Portable validation for an already trusted capture. This is not a plug-in
// state parser, a file import grant, or a Windows/Linux/macOS migration rule.
// The exact class AND binary hash of the source must match a fresh instance.
inline bool matchesCapturedState(const rack::scene::PluginKey& target,
                                 const rack::scene::PluginKey& captureIdentity,
                                 std::span<const std::uint8_t> requested,
                                 std::span<const std::uint8_t> captured) noexcept {
    return target==captureIdentity && !requested.empty() &&
        requested.size()<=rack::scene::maxSlotBytes && requested.size()==captured.size() &&
        std::equal(requested.begin(),requested.end(),captured.begin());
}
}
