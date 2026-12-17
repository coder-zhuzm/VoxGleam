#include "core/playback/mac_output_lease.hpp"
#include <cstdio>

namespace {
using namespace voxgleam::playback::mac_output;
struct Clips {
    int count=2,length=512;
    double rate=44100;
    std::array<std::array<float,512>,2> source{};
    Clips() { source[0].fill(0.25f); source[1].fill(-0.5f); }
    const float* at(int i) const noexcept { return source[i].data(); }
};
}
int main() {
    using namespace voxgleam::playback::mac_output;
    std::shared_ptr<const Clips> owner=std::make_shared<const Clips>();
    const std::weak_ptr<const Clips> held=owner;
    const Endpoint speaker{"local-output",11,"Speakers",{},{2},Transport::builtIn,48000};
    const Endpoint mic{"local-input",13,"Microphone",{1},{},Transport::builtIn,48000};
    Snapshot list{true,{speaker,mic}};
    Lease a,b;
    auto changed=speaker;
    changed.output.source=5;
    if (a.prepare(mic,list,owner) || a.prepare(changed,list,owner)) return 1;
    changed.transport=Transport::aggregate;
    if (Lease::supported(changed)) return 2;
    const auto key=a.prepare(speaker,list,owner);
    if (!key || b.prepare(speaker,list,owner)) return 3;
    owner.reset();
    std::array<float,32> left{},right{};
    float* outputs[]{left.data(),right.data()};
    if (held.expired() || !Lease::render(key,outputs,2,32) || left[0] || right[0]) return 4;
    a.player.setPlaying(true);
    if (!Lease::render(key,outputs,2,32) || left[0]!=.25f || left!=right || a.player.position()!=32) return 5;
    a.player.setPlaying(false);
    if (!Lease::render(key,outputs,2,32) || left[0] || right[0] || a.player.position()!=32) return 6;
    a.player.setPlaying(true);
    Lease::revoke(key); // device removed
    left.fill(2.f);
    if (Lease::render(key,outputs,2,32) || left[2] || !a.lost() || held.expired()) return 7;
    if (!a.retire() || !held.expired()) return 8;
    const auto fresh=b.prepare(speaker,list,std::make_shared<const Clips>());
    if (!fresh || fresh==key) return 9;
    Lease::revoke(key);
    if (b.lost() || Lease::render(key,outputs,2,32)) return 10;
    b.player.select(1);
    b.player.seek(42);
    Lease::render(fresh,outputs,2,32);
    b.player.setPlaying(true);
    if (!Lease::render(fresh,outputs,2,32) || left[1]!=-.5f || b.player.position()!=74) return 11;
    if (Lease::render(fresh,outputs,1,32) || !b.lost() || left[0]) return 12;
    if (!b.retire()) return 13;
    std::puts("PASS independent output-only lease: inactive until play, pause, seek, lane, loss, "
              "silent late callback, explicit reopen, old event rejected, malformed channel closed.");
}
