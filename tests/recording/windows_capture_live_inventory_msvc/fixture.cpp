#include "core/recording/windows_capture_live_inventory.hpp"
#include <cstdio>
#include <stdexcept>
#include <thread>

namespace inv=voxgleam::recording::windows_capture_live_inventory;
using inv::Phase;
inv::Time fakeNow;
inv::Time clockNow() noexcept {return fakeNow;}
void need(bool ok,const char* why) {if(!ok) throw std::runtime_error(why);}
void add(inv::WatchEpoch& epoch,inv::sel::ObservedRow row) {
    if(epoch.acceptingInitialAddition()) epoch.added(std::move(row));
}
int main() try {
    // No NativeWatch::start, enumeration, permission, or activation in CI.
    inv::WatchEpoch first;
    need(first.rows().empty(),"premature catalog");
    add(first,{L"same-interface-A",L"Identical",true,true});
    add(first,{L"same-interface-B",L"Identical",true,true});
    add(first,{L"not-enabled",L"Not enabled",false,true});
    need(first.rows().empty(),"rows escaped initial enumeration");
    first.enumerationCompleted();
    const auto rows=first.rows();
    need(rows.size()==2,"expected two enabled exact rows");
    const auto selected=first.choose(rows[1]);
    need(selected && selected->active() && selected->pathForActivation()==L"same-interface-B","wrong row or name fallback");
    // Late native topology is always invalidating; nothing directly calls UI.
    std::jthread stopped([&]{first.revoke();});
    stopped.join();
    need(first.phase()==Phase::revoked && !selected->active() && !first.choose(rows[1]) &&
         first.rows().empty(),"late notification left old target live");
    add(first,{L"same-interface-B",L"Identical",true,true});
    first.enumerationCompleted();
    need(first.phase()==Phase::revoked && !selected->active(),"reappearance resurrected the retired target");
    inv::WatchEpoch different;
    add(different,{L"same-interface-A",L"Identical",true,true});
    add(different,{L"same-interface-B",L"Identical",true,true});
    different.enumerationCompleted();
    const auto replacement=different.rows();
    need(replacement.size()==2 && !different.choose(rows[1]) && different.choose(replacement[1]),
         "an identical path/row from another watcher was admitted");
    need(!different.acceptingInitialAddition() && different.phase()==Phase::revoked &&
         !different.choose(replacement[1]),"post-enumeration Added failed to withdraw the catalog immediately");
    inv::WatchEpoch interrupted;
    add(interrupted,{L"A",L"A",true,true});
    interrupted.revoke();
    interrupted.enumerationCompleted();
    need(interrupted.rows().empty() && interrupted.phase()==Phase::revoked,
         "stop/update while initial enumeration was accepted");
    inv::WatchEpoch incomplete;
    need(incomplete.acceptingInitialAddition(),"missing pending initial notification");
    incomplete.enumerationCompleted();
    incomplete.added({L"late-property-read",L"Late",true,true});
    need(incomplete.phase()==Phase::revoked && incomplete.rows().empty(),
         "partial initial snapshot produced a positive row lease");
    inv::WatchEpoch timedOut(&clockNow);
    add(timedOut,{L"on-time-row",L"On time",true,true});
    fakeNow+=std::chrono::seconds(5);
    need(timedOut.phase()==Phase::revoked,"bounded native enumeration timed out without retiring its epoch");
    timedOut.enumerationCompleted();
    need(timedOut.rows().empty(),"late enumeration completion revived a timed-out epoch");
    std::puts("PASS exact Capture DeviceInterface watch epoch: bounded initial watch, no stale/replaced/stopped rows; no real native calls");
    return 0;
} catch(const std::exception& e) {
    std::fprintf(stderr,"FAIL %s\n",e.what());
    return 1;
}
