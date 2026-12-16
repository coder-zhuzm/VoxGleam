#include "core/rack/endpoint_inventory.hpp"
#include <iostream>
#include <stdexcept>

using namespace voxgleam::rack;
namespace {
void check(const PanelGuard& g,PanelState state) {
    if(g.state()!=state || g.mayActivate()) throw std::runtime_error("panel must stay disarmed");
}
}
int main() {
    PanelGuard g;
    check(g,PanelState::disconnected);
    g.observed({InventoryStatus::ok,8,7,12}); // reject unsolicited/stale inventory
    check(g,PanelState::disconnected);
    g.checking();
    check(g,PanelState::checking);
    g.observed({InventoryStatus::ok,8,7,12});
    check(g,PanelState::candidates);
    if(g.inventory().candidatePairs!=12) return 1;
    g.checking(); g.observed({InventoryStatus::ok,3,3,0});
    check(g,PanelState::noPair);
    g.checking(); g.occupiedByOwner(); g.observed({InventoryStatus::ok,2,2,1});
    check(g,PanelState::occupied); // metadata cannot override an owner fault
    g.reset(); check(g,PanelState::disconnected);
    g.checking(); g.observed({InventoryStatus::failed});
    check(g,PanelState::fault);
    g.checking(); g.observed({InventoryStatus::unavailable});
    check(g,PanelState::unsupported);
    g.checking(); g.observed({InventoryStatus::cancelled});
    check(g,PanelState::disconnected);
#if !defined(_WIN32) && !defined(__APPLE__)
    // Only the portable fallback is linked into this panel state unit test.
    if(readEndpointInventory().status!=InventoryStatus::unavailable) return 1;
    std::stop_source stopped;
    stopped.request_stop();
    if(readEndpointInventory(stopped.get_token()).status!=InventoryStatus::cancelled) return 1;
#endif
    std::cout<<"PASS all panel states stay disarmed; stale observations cannot claim device ownership\n";
}
