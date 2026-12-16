#include "core/routing/output_page_projection.hpp"
#include <cstdio>
#include <stdexcept>
#include <type_traits>

namespace p=voxgleam::routing::output_page;
namespace r=voxgleam::routing;
namespace x=r::external_sink;
namespace rec=voxgleam::recording;

namespace {
static_assert(!std::is_constructible_v<p::Controller<false>,p::FixtureOwner&,bool>);
void check(bool z,const char* why) { if(!z) throw std::runtime_error(why); }
constexpr rec::Tracks selected{true,true,false,true};
constexpr p::Local local{1,23,48000,true,true,true,{false,false,1.f},false,{true,.4f,false}};
p::External ready(p::Id revision,p::Id epoch) noexcept {
    x::View seen;
    seen.epoch=epoch;
    seen.phase=x::Phase::readyMuted;
    seen.topology=x::TopologyLease::held;
    return {revision,local.source,p::Format::verified,seen,{},{}};
}

void passive() {
    p::Controller<> ordinary;
    auto online=ready(1,44);
    p::Observation observed{local,online,{1,9,23,p::TakeState::saved,selected,500,1000,500,
                                         rec::TakeStatus::published,true}};
    ordinary.observed(observed);
    const auto readonly=ordinary.view();
    check(!readonly.synthetic && !readonly.monitorReady && !readonly.streamReady &&
          !readonly.mayRecord && !readonly.mayChooseFolder && !readonly.mayStop &&
          readonly.monitor.active && readonly.raw==p::RawState::preserved &&
          readonly.external==p::OutputHealth::readyMuted,"ordinary snapshot not passive/accurate");
    auto intent=readonly.controls;
    intent.monitor.enabled=true;
    check(!ordinary.mix(readonly,intent) && !ordinary.record(readonly,selected) &&
          !ordinary.folder(readonly) && !ordinary.stop(readonly),"regular build granted an action");
    observed.take.originalMono=false;
    ordinary.observed(observed);
    check(ordinary.view().raw==p::RawState::notCommitted &&
          ordinary.view().seen.take.state==p::TakeState::failed,
          "claimed raw saved without its original mono receipt");
    p::FixtureOwner fake;
    p::Controller<true> explicitButNotEntered(fake,false);
    explicitButNotEntered.observed(observed);
    check(!explicitButNotEntered.view().synthetic &&
          !explicitButNotEntered.record(explicitButNotEntered.view(),selected),
          "building the fixture was treated as runtime consent");
}

void isolatedCommands() {
    p::FixtureOwner fake;
    check(fake.observe(local) && fake.observe(ready(1,55)),"inject fake endpoint and source");
    p::Controller<true> lab(fake,true);
    auto v=lab.view();
    check(v.synthetic && v.monitorReady && v.streamReady && !v.controls.monitor.enabled &&
          !v.controls.stream.enabled,"fixture should start muted");
    auto intent=v.controls;
    intent.monitor.enabled=true;
    intent.monitorVoice=true;
    check(lab.mix(v,intent),"monitor click");
    v=lab.view();
    check(v.controls.monitor.enabled && v.controls.monitorVoice && !v.controls.stream.enabled,
          "monitor enabled external output");
    auto both=v.controls;
    both.monitor.gain=.9f;
    both.stream.gain=.7f;
    check(!lab.mix(v,both),"one gesture changed both buses");
    auto stream=v.controls;
    stream.stream={true,false,.5f};
    check(lab.mix(v,stream),"stream independent while monitor command pending");
    const auto m=fake.takeCommand(p::Intent::monitor),s=fake.takeCommand(p::Intent::stream);
    check(m && s && m->source==23 && m->endpoint==0 && m->earVoice &&
          s->source==23 && s->endpoint==55 && s->bus.gain==.5f && !s->earVoice,
          "commands went to the wrong branch/lease");
    v=lab.view();
    auto stopMonitor=v.controls;
    stopMonitor.monitor.enabled=false; // panel still has the previous Ear=true bit
    check(stopMonitor.monitorVoice && lab.mix(v,stopMonitor),"monitor off blocked by stale Ear button");
    const auto off=fake.takeCommand(p::Intent::monitor);
    check(off && !off->earVoice && !off->bus.enabled && lab.view().controls.stream.enabled,
          "monitor off stopped external output");

    v=lab.view();
    auto future=v.controls; future.stream.gain=.7f;
    check(lab.mix(v,future),"queue an external gain command");
    auto disconnected=ready(2,55);
    disconnected.transport.reason=x::Fault::targetLost;
    disconnected.transport.phase=x::Phase::needsDrain;
    check(fake.observe(disconnected) && !fake.takeCommand(p::Intent::stream) &&
          lab.view().external==p::OutputHealth::disconnected && !lab.view().streamReady &&
          lab.view().monitorReady,"queued intent survived stale device/fault changed monitor availability");
    check(!fake.observe(ready(3,55)),"revoked external generation quietly reopened");
    check(!lab.mix(v,future),"old button replayed a dead epoch");
    check(fake.observe(ready(4,56)) && lab.view().streamReady,"fresh explicitly injected target did not appear");
}

void recordWhileExternalFails() {
    p::FixtureOwner fake;
    check(fake.observe(local) && fake.observe(ready(1,701)),"setup");
    p::Controller<true> lab(fake,true);
    auto now=lab.view();
    check(lab.folder(now) && fake.takeCommand(p::Intent::folder),"fake folder chooser intent");
    check(lab.record(now,selected),"explicit Record");
    const auto take=fake.takeCommand(p::Intent::record);
    check(take && take->take && p::sameTracks(take->tracks,selected),"tracks not pinned to take");
    const auto req=take->take;
    check(fake.observe(p::Take{1,req,23,p::TakeState::recording,selected,
                              0,0,128,rec::TakeStatus::capturing,false}),"fixture start receipt");
    auto update=ready(2,701);
    update.format=p::Format::mismatch;
    update.transport.phase=x::Phase::needsDrain;
    update.transport.reason=x::Fault::unverifiedOpen;
    check(fake.observe(update) && lab.view().external==p::OutputHealth::badFormat,
          "concrete format mismatch not identified");
    auto uncertain=update;
    uncertain.revision=3;
    uncertain.format=p::Format::unknown;
    check(fake.observe(uncertain) && lab.view().external==p::OutputHealth::unverified,
          "unsupported proof claimed an established format error");
    auto drift=ready(4,702);
    drift.transport.phase=x::Phase::needsDrain;
    drift.transport.reason=x::Fault::badClock;
    check(fake.observe(drift) && lab.view().external==p::OutputHealth::badClock,
          "external frame clock error masked");
    now=lab.view();
    check(now.raw==p::RawState::pinned && now.seen.take.state==p::TakeState::recording &&
          now.seen.take.frames==128 && now.mayStop && !now.mayRecord && !now.streamReady &&
          !lab.folder(now),"second output fault corrupted the active take or made Stop unavailable");
    check(lab.stop(now),"explicit Stop after external failure");
    const auto stop=fake.takeCommand(p::Intent::stop);
    check(stop && stop->take==req && lab.view().seen.take.state==p::TakeState::stopping &&
          lab.view().raw==p::RawState::pinned,"Stop press was treated as full publication");
    auto final=p::Take{2,req,23,p::TakeState::saved,selected,5000,5384,384,rec::TakeStatus::published,false};
    check(!fake.observe(final),"accepted receipt without raw channel");
    final.originalMono=true;
    auto wrong=final;
    ++wrong.request;
    check(!fake.observe(wrong) && fake.observe(final) && lab.view().raw==p::RawState::preserved &&
          lab.view().seen.take.frames==384,"exact raw receipt missing after both faults");
    auto empty=drift;
    empty.revision=5; empty.transport.reason=x::Fault::queueUnderflow;
    empty.transport.queue.underruns=1;
    check(fake.observe(empty) && lab.view().external==p::OutputHealth::underflow &&
          lab.view().raw==p::RawState::preserved &&
          lab.view().seen.take.state==p::TakeState::saved,"later output fault rewrote saved take");
    check(lab.record(lab.view(),{false,true,false,false}) &&
          lab.stop(lab.view()) && !fake.takeCommand(p::Intent::record) &&
          !fake.takeCommand(p::Intent::stop) && lab.view().seen.take.state==p::TakeState::noFrames,
          "Stop posted before synthetic writer accepted did not suppress file intent");
}
}

int main() try {
    passive();
    isolatedCommands();
    recordWhileExternalFails();
    std::puts("PASS D6 software output UX: passive standard UI, isolated fixture intents, faults and exact pinned raw receipt");
    return 0;
} catch(const std::exception& e) {
    std::fprintf(stderr,"FAIL: %s\n",e.what());
    return 1;
}
