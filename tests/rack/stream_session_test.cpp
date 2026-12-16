#include "core/rack/stream_session.hpp"
#include <array>
#include <atomic>
#include <cstdio>
#include <stdexcept>
#include <thread>

namespace {
using namespace voxgleam::rack;
void check(bool ok,const char* why) { if (!ok) throw std::runtime_error(why); }

StreamCheck observed(DeviceRoute route) {
    return {{route,route.rate,route.rate,route.frames,route.frames,2,2,
             Layout::planarFloat32,Clock::commonCallback,true,true},
             Monitoring::reviewedSoftwareOnly};
}
CallbackControls monitor() {
    CallbackControls controls;
    controls.mix.armed=true;
    return controls;
}

// Simulated native boundary: keep old buffers deliberately dirty. Use the
// actual bridge, device channel mapping and DSP, not a mocked mixer.
struct FakeDuplex {
    StreamSession session;
    DeviceRoute route{11,22,33,48000,128,1};
    std::array<float,256> mic{},other{},left{},right{};
    std::array<const float*,2> in{other.data(),mic.data()};
    std::array<float*,2> out{left.data(),right.data()};

    Id openPending() {
        check(session.select(route),"manual select");
        auto id=session.begin(route,observed(route));
        check(id && session.state()==StreamState::opening,"open requested");
        return id;
    }
    Result render(Id id) {
        left.fill(.99f); right.fill(.99f);
        return session.process(id,in,out,route.frames);
    }
    void silent(Id id) {
        const auto result=render(id);
        check(result.status==Status::stopped && result.levels.mix==0,"block must stop");
        for (unsigned i=0;i<route.frames;++i)
            check(left[i]==0 && right[i]==0,"no stale output");
    }
    void audible(Id id) {
        mic.fill(.2f); other.fill(.8f);
        check(render(id).status==Status::ok && render(id).status==Status::ok,"active render");
        check(std::abs(left[route.frames-1]-.2f)<.0001f && right==left,"explicit microphone, mono centre");
    }
    Id live() {
        const auto id=openPending();
        silent(id);
        check(!session.publish(id,monitor()),"no control before native receipt");
        check(session.started(id,observed(route)) && session.state()==StreamState::live,"exact start");
        silent(id);
        check(session.publish(id,monitor()),"arm after verification");
        audible(id);
        return id;
    }
    void drain(Id id,StreamState reason) {
        check(session.state()==reason && session.needsClose(),"first trip retained");
        silent(id);
        check(!session.closed(id,CloseReceipt::unknown) && !session.closed(id,CloseReceipt::failed) &&
              !session.closed(id+1,CloseReceipt::closedAndDrained),"no unproven close");
        session.stop();
        check(session.state()==reason && !session.select(route) && !session.begin(route,observed(route)) &&
              !session.started(id,observed(route)) && !session.publish(id,monitor()),"no reopen during close");
        silent(id);
        check(session.closed(id,CloseReceipt::closedAndDrained),"quiescent close");
        check(session.state()==StreamState::idle && !session.needsClose() &&
              !session.begin(route,observed(route)) && !session.started(id,observed(route)),
              "replug requires new selection and approval");
        silent(id);
    }
};

void rejectUnverified() {
    FakeDuplex d;
    d.silent(0);
    const auto bad=[&](auto change) {
        auto fresh=observed(d.route);
        change(fresh);
        check(d.session.select(d.route) && !d.session.begin(d.route,fresh) &&
              d.session.state()==StreamState::idle,"unverified route never requests acquisition");
        const auto id=d.openPending();
        check(!d.session.started(id,fresh),"reject drift during opening");
        d.drain(id,StreamState::changed);
    };
    bad([](auto& c){c.monitoring=Monitoring::unknown;});
    bad([](auto& c){c.monitoring=Monitoring::hardwareDirect;});
    bad([](auto& c){c.facts.clock=Clock::unknown;});
    bad([](auto& c){c.facts.clock=Clock::independent;});
    bad([](auto& c){c.facts.activePair=false;});
    bad([](auto& c){c.facts.explicitRoutingApproved=false;});
    bad([](auto& c){c.facts.endpoint.playback=999;});
    bad([](auto& c){c.facts.endpoint.monoChannel=0;});
    bad([](auto& c){c.facts.inputRate=44100;});
    bad([](auto& c){c.facts.outputFrames=256;});
    bad([](auto& c){c.facts.layout=Layout::interleavedFloat32;});
    auto different=d.route;
    different.capture=99;
    check(d.session.select(d.route) && !d.session.begin(different,observed(d.route)),
          "must confirm displayed endpoints");
    for (int drift=0;drift<3;++drift) {
        const auto id=d.openPending();
        auto now=observed(d.route);
        if (drift==0) now.facts.clock=Clock::measuredShared;
        if (drift==1) now.facts.inputChannels=3;
        if (drift==2) {
            now.facts.layout=Layout::interleavedFloat32;
            now.facts.preparedInterleavingAdapter=true;
        }
        check(preflight(d.route,now.facts)==PlanState::ready && !d.session.started(id,now),
              "a different valid plan still needs explicit review");
        d.drain(id,StreamState::changed);
    }
}

void matrix(unsigned rate,unsigned frames) {
    FakeDuplex d;
    d.route.rate=rate; d.route.frames=frames;
    const auto cancelled=d.openPending();
    d.session.stop();
    d.drain(cancelled,StreamState::stopping);
    const auto permissionLost=d.openPending();
    auto revoked=observed(d.route);
    revoked.facts.explicitRoutingApproved=false;
    check(!d.session.revalidate(permissionLost,revoked) &&
          !d.session.started(permissionLost,observed(d.route)),"revoked pending open cannot finish");
    d.drain(permissionLost,StreamState::changed);
    const auto occupied=d.openPending();
    check(d.session.signalFault(occupied,RouteFault::busy),"real acquisition failure");
    d.drain(occupied,StreamState::busy);
    const auto first=d.live();
    check(!d.session.closed(first,CloseReceipt::closedAndDrained) && !d.session.select(d.route),
          "no close/reselection without stopping");
    check(d.session.signalFault(first,RouteFault::disconnected),"unplug");
    d.drain(first,StreamState::disconnected);
    const auto next=d.openPending();
    check(first!=next && !d.session.started(first,observed(d.route)) &&
          !d.session.signalFault(first,RouteFault::changed) && !d.session.publish(first,monitor()),
          "stale receipt, event and controls cannot revive replacement");
    d.silent(first); d.silent(next);
    check(d.session.started(next,observed(d.route)),"new session");
    d.silent(first); d.silent(next);
    check(!d.session.publish(first,monitor()),"no stale arming");
    d.silent(next);
    check(d.session.publish(next,monitor()),"arm correct epoch");
    d.audible(next);
    d.silent(first);
    check(!d.session.signalFault(first,RouteFault::disconnected) &&
          !d.session.signalFault(next|(Id{1}<<63),RouteFault::disconnected),"stale/overflow token");
    d.audible(next);
    auto changed=observed(d.route);
    check(d.session.revalidate(next,changed),"still exact");
    changed.facts.clock=Clock::unknown;
    check(!d.session.revalidate(next,changed),"loss of clock evidence");
    d.drain(next,StreamState::changed);
    const auto final=d.live();
    d.session.stop();
    d.drain(final,StreamState::stopping);
}

void errorPaths() {
    FakeDuplex d;
    auto id=d.live();
    auto alias=d.out;
    alias[1]=d.other.data();
    check(d.session.process(id,d.in,alias,d.route.frames).status==Status::invalidBuffers &&
          d.other.front()==.8f,"drop aliased block without overwriting input");
    check(d.session.process(id,d.in,alias,d.route.frames).status==Status::invalidBuffers &&
          d.other.front()==.8f,"no unsafe write while disarmed");
    d.drain(id,StreamState::badBlock);
    id=d.live();
    std::array<const float*,3> remapped{d.in[0],d.in[1],d.in[0]};
    check(d.session.process(id,remapped,d.out,d.route.frames).status==Status::invalidBuffers &&
          d.left.front()==0 && d.right.front()==0,"native capture shape changed");
    d.drain(id,StreamState::badBlock);
    id=d.live();
    auto invalid=monitor(); invalid.mix.mainGain=99;
    check(d.session.publish(id,invalid) && d.render(id).status==Status::invalidControls &&
          d.left.front()==0 && d.right.front()==0,"invalid controls trip");
    d.drain(id,StreamState::badControls);
    id=d.live();
    unsigned queued=0;
    while (queued<64 && d.session.publish(id,monitor())) ++queued;
    check(queued && queued<64,"full control queue closes instead of dropping mute");
    d.drain(id,StreamState::controlOverflow);
}

void stopAndJoin() {
    FakeDuplex d;
    const auto id=d.live();
    std::atomic_bool rendering{false},stopReturned{false},silent{true};
    std::jthread driver([&] {
        while (!stopReturned.load(std::memory_order_acquire)) {
            (void)d.render(id);
            rendering.store(true,std::memory_order_release);
        }
        for (int i=0;i<64;++i) {
            if (d.render(id).status!=Status::stopped || d.left[0]!=0 || d.right[127]!=0)
                silent=false;
        }
    });
    while (!rendering.load(std::memory_order_acquire)) std::this_thread::yield();
    d.session.stop();
    stopReturned.store(true,std::memory_order_release);
    const bool locked=!d.session.closed(id,CloseReceipt::failed) && !d.session.select(d.route);
    driver.join();
    check(locked && silent.load(),"continued callbacks after failed stop cannot leak sound");
    d.drain(id,StreamState::stopping);
}

void concurrentUnplug() {
    FakeDuplex d;
    constexpr int cycles=500;
    std::atomic<Id> request{0},done{0};
    std::atomic_bool success{true};
    std::jthread driver([&](std::stop_token stop) {
        Id last=0;
        while (!stop.stop_requested()) {
            const auto id=request.load(std::memory_order_acquire);
            if (id==last) { std::this_thread::yield(); continue; }
            if (!d.session.signalFault(id,RouteFault::disconnected)) success=false;
            last=id;
            done.store(id,std::memory_order_release);
        }
    });
    for (int i=0;i<cycles;++i) {
        const auto id=d.openPending();
        request.store(id,std::memory_order_release);
        (void)d.session.started(id,observed(d.route));
        while (done.load(std::memory_order_acquire)!=id) std::this_thread::yield();
        check(success.load(),"unplug must win over racing startup");
        d.drain(id,StreamState::disconnected);
    }
}
}

int main() try {
    rejectUnverified();
    for (unsigned rate:{44100U,48000U}) for (unsigned frames:{128U,256U}) matrix(rate,frames);
    errorPaths();
    stopAndJoin();
    concurrentUnplug();
    std::puts("PASS simulated duplex: 4 rate/block pairs, exact consent and clock, "
              "failed close + 64 trailing blocks, stale callbacks, bad controls/buffers, 500 startup/unplug races; no OS streams");
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr,"%s\n",e.what());
    return 1;
}
