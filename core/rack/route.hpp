#pragma once
#include "core/rack/mixer.hpp"
#include <cstdint>
#include <limits>

namespace voxgleam::rack {
// Logical token issued by the native adapter for a verified endpoint/group.
// A name is not an ID; zero means not resolved. Do not infer group by name.
using Id = std::uint64_t;
struct DeviceRoute {
    Id group{}, capture{}, playback{};
    unsigned rate{}, frames{}, monoChannel{};
    friend bool operator==(const DeviceRoute&, const DeviceRoute&) = default;
};
struct Observation {
    DeviceRoute route;
    unsigned captureChannels{}, playbackChannels{};
    bool approvedPhysicalPair{};
};
enum class RouteState { disconnected, selected, opening, live, blocked };
enum class RouteFault { none, badRoute, busy, disconnected, changed, userStopped };

class RouteGate final {
public:
    // Serialize all calls on the owner thread. An OS callback bridge must
    // publish the epoch and stop/close devices before reconfiguration.
    bool choose(DeviceRoute route) noexcept {
        revoke(RouteFault::changed);
        if (!valid(route) || !epoch_) { fault_ = RouteFault::badRoute; return false; }
        selected_ = route;
        state_ = RouteState::selected;
        fault_ = RouteFault::none;
        return true;
    }
    Id confirm(DeviceRoute visibleChoice, bool monitoringReviewed) noexcept {
        if (state_ != RouteState::selected || visibleChoice != selected_ || !monitoringReviewed) return 0;
        state_ = RouteState::opening;
        return epoch_;
    }
    bool started(Id token, const Observation& actual) noexcept {
        if (!token || token != epoch_ || state_ != RouteState::opening) return false;
        if (actual.route != selected_ || !actual.approvedPhysicalPair ||
            actual.captureChannels <= selected_.monoChannel || actual.playbackChannels != 2) {
            revoke(RouteFault::changed);
            return false;
        }
        state_ = RouteState::live;
        return true;
    }
    void deviceFault(Id token, RouteFault reason) noexcept {
        if (token && token == epoch_ && (state_ == RouteState::live || state_ == RouteState::opening))
            revoke(reason == RouteFault::none ? RouteFault::disconnected : reason);
    }
    void stop() noexcept { revoke(RouteFault::userStopped); }
    Controls gateControls(Id token, Controls intended) const noexcept {
        intended.armed = intended.armed && token && token == epoch_ && state_ == RouteState::live;
        return intended;
    }
    RouteState state() const noexcept { return state_; }
    RouteFault fault() const noexcept { return fault_; }
private:
    static bool valid(DeviceRoute route) noexcept {
        return route.group && route.capture && route.playback && route.monoChannel < 32 &&
            (route.rate == 44100 || route.rate == 48000) && (route.frames == 128 || route.frames == 256);
    }
    void revoke(RouteFault reason) noexcept {
        // Never reuse an old token; if exhausted, stay permanently disarmed.
        if (epoch_ == std::numeric_limits<Id>::max()) epoch_ = 0;
        else if (epoch_) ++epoch_;
        selected_ = {};
        state_ = reason == RouteFault::disconnected || reason == RouteFault::userStopped ?
            RouteState::disconnected : RouteState::blocked;
        fault_ = reason;
    }
    Id epoch_{1};
    DeviceRoute selected_{};
    RouteState state_{RouteState::disconnected};
    RouteFault fault_{RouteFault::none};
};
}
