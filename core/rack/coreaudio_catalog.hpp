#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include <stop_token>
#include "endpoint_inventory.hpp"

namespace voxgleam::rack::core_audio {
struct DuplexCandidate {
    // UID stays local. objectId is for the current session only and must be
    // refreshed; neither one grants permission to open a stream.
    std::string uid;
    std::uint32_t objectId{};
    unsigned rate{}, frames{};
    friend bool operator==(const DuplexCandidate&,const DuplexCandidate&)=default;
};
struct Catalog {
    Inventory summary;
    std::vector<DuplexCandidate> duplex;
};
enum class BindResult { ready, missing, ambiguous, changed };
inline BindResult revalidateExact(const DuplexCandidate& displayed,const Catalog& current) noexcept {
    if (displayed.uid.empty() || !displayed.objectId || current.summary.status!=InventoryStatus::ok) return BindResult::missing;
    const DuplexCandidate* match=nullptr;
    for(const auto& candidate:current.duplex) {
        if (candidate.uid!=displayed.uid) continue;
        if (match) return BindResult::ambiguous;
        match=&candidate;
    }
    if (!match) return BindResult::missing;
    // A changed device ID or native format requires a fresh selection.
    return *match==displayed?BindResult::ready:BindResult::changed;
}
#ifdef __APPLE__
[[nodiscard]] Catalog readCatalog(std::stop_token stop={}) noexcept;
#endif
}
