#include "core/rack/route.hpp"
#include <array>
#include <cstdio>
#include <stdexcept>

namespace { void expect(bool ok, const char* what) { if (!ok) throw std::runtime_error(what); } }
int main() try {
    using namespace voxgleam::rack;
    const DeviceRoute a{111,1,2,48000,128,1}, b{222,3,4,44100,256,0};
    RouteGate g;
    Controls intent; intent.armed = true;
    Mixer mix;
    expect(mix.prepare(48000), "prepare");
    std::array<float,128> mic, l, r;
    mic.fill(.2f);
    auto pulse = [&](Id token) { return mix.process({mic,{},{}},{l,r},g.gateControls(token,intent)); };
    expect(pulse(0).status == Status::stopped, "initial silence");
    expect(!g.choose({0,1,2,48000,128,0}), "cannot infer group");
    expect(g.choose(a) && !g.confirm(b,true) && !g.confirm(a,false), "visible route plus user confirmation required");
    const auto first = g.confirm(a,true);
    expect(first && pulse(first).status == Status::stopped && !g.confirm(a,true), "no signal before verified opening");
    expect(!g.started(first,{b,2,2,true}) && g.fault()==RouteFault::changed, "no alternate endpoint fallback");
    expect(!g.started(first,{a,2,2,true}) && pulse(first).status==Status::stopped, "late open revoked");
    expect(g.choose(a), "reselection after failed opening");
    const auto second = g.confirm(a,true);
    expect(second && second != first && !g.started(first,{a,2,2,true}), "stale callback cannot steal new route");
    expect(g.started(second,{a,2,2,true}), "matching input, output, rate and block");
    expect(pulse(second).status == Status::ok && l.back() > 0 && l.back()==r.back(), "actual mixed signal");
    g.deviceFault(first, RouteFault::disconnected);
    expect(g.state()==RouteState::live, "late failure from abandoned device ignored");
    g.deviceFault(second,RouteFault::disconnected);
    expect(pulse(second).status==Status::stopped && l[0]==0 && r.back()==0, "disconnect cuts signal");
    expect(!g.confirm(a,true) && !g.started(second,{a,2,2,true}), "not silently rearmed on reconnect");
    expect(g.choose(a), "explicit choose");
    const auto third = g.confirm(a,true);
    g.deviceFault(third,RouteFault::busy);
    expect(g.state()==RouteState::blocked && g.fault()==RouteFault::busy && pulse(third).status==Status::stopped, "busy endpoint cannot arm");
    expect(g.choose(a), "retry");
    const auto fourth = g.confirm(a,true);
    expect(!g.started(fourth,{a,1,2,true}), "selected physical channel absent");
    expect(g.choose(a), "retry");
    expect(!g.started(g.confirm(a,true),{a,2,2,false}), "physical pair unverified");
    expect(g.choose(a), "retry");
    expect(!g.started(g.confirm(a,true),{a,2,1,true}), "wrong output channels");
    expect(g.choose(a), "retry");
    const auto live = g.confirm(a,true);
    expect(g.started(live,{a,2,2,true}), "valid route may recover");
    intent.armed = false;
    expect(pulse(live).status==Status::stopped, "control remains disarmed");
    g.stop();
    expect(!g.started(live,{a,2,2,true}) && !g.confirm(a,true), "no auto restart");
    std::puts("PASS rack route: explicit pair, no fallback, startup/fault epochs, busy/disconnected, silence until reviewed and matching");
    return 0;
} catch(const std::exception& e) { std::fprintf(stderr,"%s\n",e.what()); return 1; }
