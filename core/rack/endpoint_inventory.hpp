#pragma once
#include <cstddef>
#include <cstdint>
#include <stop_token>

namespace voxgleam::rack {
enum class InventoryStatus : std::uint8_t { ok, unavailable, failed, cancelled };
struct Inventory {
    InventoryStatus status{InventoryStatus::unavailable};
    std::size_t captureCount{}, playbackCount{}, candidatePairs{};
    // Counts are candidates only. No endpoint identity, proven availability,
    // route consent, ownership, or handles leave the read-only adapter.
    const char* errorPhase{};
    std::uint32_t errorCode{};
};
#if defined(_WIN32) || defined(__APPLE__)
[[nodiscard]] Inventory readEndpointInventory(std::stop_token stop={}) noexcept;
#else
inline Inventory readEndpointInventory(std::stop_token stop={}) noexcept {
    if (stop.stop_requested()) return {InventoryStatus::cancelled};
    return {};
}
#endif

enum class PanelState : std::uint8_t { disconnected, checking, candidates, noPair, occupied, fault, unsupported };
class PanelGuard {
public:
    void reset() noexcept { state_=PanelState::disconnected; inventory_={}; }
    void checking() noexcept { state_=PanelState::checking; inventory_={}; }
    void observed(Inventory v) noexcept {
        if (state_!=PanelState::checking) return;
        inventory_=v;
        switch (v.status) {
            case InventoryStatus::ok: state_=v.candidatePairs>0?PanelState::candidates:PanelState::noPair; break;
            case InventoryStatus::failed: state_=PanelState::fault; break;
            case InventoryStatus::unavailable: state_=PanelState::unsupported; break;
            case InventoryStatus::cancelled: reset(); break;
        }
    }
    // Only a future stream owner may report actual acquisition failure.
    // Read-only inventory cannot infer occupied/free from candidate pairs.
    void occupiedByOwner() noexcept { state_=PanelState::occupied; inventory_={}; }
    [[nodiscard]] PanelState state() const noexcept { return state_; }
    [[nodiscard]] Inventory inventory() const noexcept { return inventory_; }
    [[nodiscard]] constexpr bool mayActivate() const noexcept { return false; } // no native route bridge yet
private:
    PanelState state_{PanelState::disconnected};
    Inventory inventory_{};
};
}
