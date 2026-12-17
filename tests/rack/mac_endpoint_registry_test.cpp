#include "core/rack/mac_endpoint_inventory.hpp"
#include <algorithm>
#include <cstdio>

using namespace voxgleam::rack::mac_endpoints;
int main() {
    const Endpoint mic{"mic-local",10,"Internal mic",{1},{},Transport::builtIn,48000};
    const Endpoint speaker{"spk-local",20,"Speakers",{},{2},Transport::builtIn,48000};
    const Endpoint headset{"headset-local",30,"Headset",{1,2},{2,3},Transport::bluetooth,44100};
    const Endpoint external{"usb-local",40,"Speakers",{},{2},Transport::usb,48000};
    const Snapshot original{true,{mic,speaker,headset,external}};
    constexpr auto in=Side::input,out=Side::output;
    if (!original.lookup(in,10) || original.lookup(out,10) ||
        !original.lookup(out,20) || original.lookup(in,20) ||
        !original.lookup(in,30) || !original.lookup(out,30) ||
        original.lookup(in,40) || !original.lookup(out,40)) return 1;
    auto changed=original;
    std::reverse(changed.rows.begin(),changed.rows.end());
    if (changed.retain(in,&mic)!=10 || changed.retain(out,&speaker)!=20 ||
        changed.retain(out,&external)!=40 || changed.retain(in,nullptr)) return 2;
    changed.rows.pop_back();
    if (changed.retain(in,&mic) || changed.retain(out,&speaker)!=20) return 3;
    changed.rows[0].object=20;
    if (changed.lookup(out,20)) return 4;
    changed=original;
    changed.rows[0].uid=external.uid;
    if (changed.lookup(in,10) || changed.lookup(out,40)) return 5;
    changed=original;
    changed.rows[0].uid="changed";
    changed.rows[1].object=42;
    changed.rows[2].input.source=21;
    changed.rows[3].rate=44100;
    if (changed.retain(in,&mic) || changed.retain(out,&speaker) ||
        changed.retain(in,&headset) || changed.retain(out,&external)) return 6;
    changed=original;
    changed.rows[2].input.channels=0;
    if (changed.lookup(in,30) || !changed.lookup(out,30)) return 7;
    changed.ok=false;
    if (changed.retain(in,&mic) || changed.retain(out,&speaker)) return 8;
#ifdef __APPLE__
    std::stop_source stop;
    stop.request_stop();
    auto* volatile linked=&readSnapshot;
    if (linked(stop.get_token()).ok) return 9; // cancels before the first HAL call
#endif
    std::puts("PASS split, duplex, same labels, reorder, removal, changed port/format, "
              "ambiguous identity and failed snapshots. No hardware access.");
}
