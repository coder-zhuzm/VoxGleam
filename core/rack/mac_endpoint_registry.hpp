#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace voxgleam::rack::mac_endpoints {

// Presentation snapshot only, separate from CoreAudio's reviewed live duplex
// allowlist. An Endpoint is never a grant to open, monitor or combine devices.
enum class Side { input, output };
enum class Transport { builtIn, usb, bluetooth, aggregate, virtualDevice, other };
struct Port {
    unsigned channels{};
    std::uint32_t source{}; // Current HAL data source, when reported (e.g. jack change).
    friend bool operator==(const Port&,const Port&)=default;
};
struct Endpoint {
    std::string uid; // keep local; neither a row label nor a persisted preference
    std::uint32_t object{};
    std::string name;
    Port input,output;
    Transport transport{Transport::other};
    unsigned rate{}; // nominal only; 0 if unknown
    const Port& port(Side side) const noexcept { return side==Side::input?input:output; }
    friend bool operator==(const Endpoint&,const Endpoint&)=default;
};
struct Snapshot {
    bool ok{};
    std::vector<Endpoint> rows;
    const Endpoint* lookup(Side side,std::uint32_t object) const noexcept {
        if (!ok || !object) return nullptr;
        const Endpoint* found=nullptr;
        for (const auto& row:rows) {
            if (row.object!=object) continue;
            if (found || !row.port(side).channels || row.uid.empty() || row.name.empty()) return nullptr;
            found=&row;
        }
        if (found)
            for (const auto& row:rows)
                if (&row!=found && row.uid==found->uid) return nullptr;
        return found;
    }
    // No name/ordinal fallback. A newly selected input need not have any
    // output, and a newly selected output need not have any input.
    std::uint32_t retain(Side side,const Endpoint* previous) const noexcept {
        if (previous)
            if (const auto* now=lookup(side,previous->object); now && *now==*previous)
                return now->object;
        return 0;
    }
};

}
