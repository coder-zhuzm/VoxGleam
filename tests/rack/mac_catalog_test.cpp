#include "core/rack/coreaudio_catalog.hpp"
#include <cstdio>

using namespace voxgleam::rack;
using namespace voxgleam::rack::core_audio;
int main() {
    const DuplexCandidate exact{"uid-one",10,48000,128};
    Catalog c{{InventoryStatus::ok,2,2,2},{exact,{"other-uid",11,48000,128}}};
    if (revalidateExact(exact,c)!=BindResult::ready) return 1;
    c.duplex[0].rate=44100;
    if (revalidateExact(exact,c)!=BindResult::changed) return 2;
    c.duplex[0]=exact;
    c.duplex[0].objectId=555;
    if (revalidateExact(exact,c)!=BindResult::changed) return 3;
    c.duplex[1].uid=exact.uid;
    if (revalidateExact(exact,c)!=BindResult::ambiguous) return 4;
    c.summary.status=InventoryStatus::failed;
    if (revalidateExact(exact,c)!=BindResult::missing) return 5;
    c.summary.status=InventoryStatus::ok;
    c.duplex.clear();
    if (revalidateExact(exact,c)!=BindResult::missing) return 6;
    std::puts("PASS Mac local route catalog: exact UID, object and native format, reject disappeared, changed or duplicate identity");
}
