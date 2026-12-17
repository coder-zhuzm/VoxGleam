#include "core/rack/mac_device_owner.hpp"
#include <array>
#include <cstdio>
#include <stdexcept>

namespace {
using namespace voxgleam::rack;
using namespace voxgleam::rack::core_audio;
using Time=DuplexMonitor::Time;
void check(bool ok,const char* why) { if (!ok) throw std::runtime_error(why); }

struct Hal final:DuplexHal {
    static DuplexCandidate device() { return {"PRIVATE-UID",18,48000,128}; }
    static DuplexCandidate sibling() { return {"PRIVATE-OTHER",19,44100,256}; }
    static Catalog catalog() { return {{InventoryStatus::ok,2,2,2},{device(),sibling()}}; }
    Snapshot read(const DuplexCandidate& d) noexcept override {
        ++reads;
        return {catalog(),{d,PhysicalTransport::physical,
            {d.rate,d.frames,inputChannels,Layout::planarFloat32,true},
            {d.rate,d.frames,2,Layout::planarFloat32,true},true,true,false,true,true}};
    }
    Acquisition watch(std::uint32_t id,std::shared_ptr<CycleReceiver> r) noexcept override {
        if (callback) return Acquisition::busy;
        ++watches; activeId=id; callback=std::move(r); return Acquisition::ok;
    }
    Acquisition start(std::uint32_t id,const CycleReceiver& r) noexcept override {
        if (activeId!=id || callback.get()!=&r) return Acquisition::rejected;
        ++starts; return rejectStart?Acquisition::rejected:Acquisition::ok;
    }
    CloseReceipt close(std::uint32_t id,const CycleReceiver& r) noexcept override {
        if (activeId!=id || callback.get()!=&r) return CloseReceipt::unknown;
        ++closes;
        if (fakeClose!=CloseReceipt::closedAndDrained) return fakeClose;
        activeId=0; callback.reset(); return CloseReceipt::closedAndDrained;
    }
    std::shared_ptr<CycleReceiver> callback;
    std::uint32_t activeId{};
    unsigned reads{},watches{},starts{},closes{};
    unsigned inputChannels{2};
    bool rejectStart{};
    CloseReceipt fakeClose{CloseReceipt::closedAndDrained};
};

struct Buffers {
    Buffers() { mic.fill(.37f);other.fill(.79f); }
    Disposition pump(CycleReceiver& r) {
        tick+=128;
        const std::array<InputBuffer,2> input{{{other},{mic}}};
        const std::array<OutputBuffer,2> output{{{left},{right}}};
        left.fill(.99f);right.fill(.99f);
        return r.cycle({18,input,output,tick,tick+256,true});
    }
    void muted(CycleReceiver& r) {
        check(pump(r)==Disposition::silence && left[0]==0 && right.back()==0,"both native blocks zeroed");
    }
    void audible(CycleReceiver& r) {
        check(pump(r)==Disposition::written && pump(r)==Disposition::written &&
            std::abs(left.back()-.37f)<.0001f && left==right,"selected physical mic only, centred");
    }
    double tick{};
    std::array<float,128> mic{},other{},left{},right{};
};

void unavailable() {
    MacDeviceOwner<DuplexMonitor> owner;
    const auto rev=owner.beginRefresh();
    check(owner.acceptCatalog(rev,Hal::catalog()) && owner.select(rev,1,2),"view only catalog works");
    const auto v=owner.view();
    check(v.phase==OwnerPhase::unavailable && !v.actualFormatVerified && v.rate==48000 &&
        !v.mayReviewConnection && !owner.reviewConnection({}),"no native runtime means cannot connect");
}

void happyAndRevoked() {
    Hal hal;
    DuplexMonitor backend(hal);
    MacDeviceOwner owner(&backend);
    auto rev=owner.beginRefresh();
    const auto stale=rev;
    rev=owner.beginRefresh();
    check(!owner.acceptCatalog(stale,Hal::catalog()) && owner.acceptCatalog(rev,Hal::catalog()),
          "new catalog survives late request");
    check(!owner.select(stale,1,2) && !owner.select(rev,1,0) && !owner.select(rev,1,33) &&
        owner.select(rev,1,2) && owner.routeRow(rev,2).nominalRate==44100,"display requires exact selected row");
    check(owner.view().rate==48000 && owner.view().physicalInput==2 && !owner.view().actualFormatVerified &&
        !hal.reads && !hal.starts,"nominal view is not start");
    auto challenge=owner.reviewConnection({});
    check(challenge && !owner.confirmConnection(challenge,true,false,{}) &&
        !owner.confirmConnection(challenge,true,true,{}) && !hal.starts,"rejected hardware review cannot replay");
    challenge=owner.reviewConnection({});
    check(!owner.confirmConnection(challenge,true,true,Time{}+std::chrono::seconds(30)) &&
        !hal.starts,"expired confirmations cannot open");
    challenge=owner.reviewConnection({});
    const auto newRev=owner.beginRefresh();
    check(owner.acceptCatalog(newRev,Hal::catalog()) &&
          !owner.confirmConnection(challenge,true,true,{}) && !hal.starts,
          "refresh invalidates confirmation");
    challenge=owner.reviewConnection({});
    check(owner.confirmConnection(challenge,true,true,{}) && hal.starts==1 &&
        hal.activeId==18 && owner.view().phase==OwnerPhase::opening &&
        !owner.view().actualFormatVerified && !owner.reviewMonitor({}),"explicit connect only");
    check(!owner.confirmConnection(challenge,true,true,{}) && hal.starts==1 &&
        !owner.select(newRev,2,1),"no automatic substitution");
    Buffers block;
    auto old=hal.callback;
    block.muted(*old);
    owner.service({});
    check(!owner.view().actualFormatVerified,"needs two observed cycles");
    block.muted(*old);
    owner.service({});
    check(owner.view().actualFormatVerified && owner.view().phase==OwnerPhase::readyMuted &&
        !owner.confirmMonitor(challenge,true,{}),"first connection confirmation is not monitor confirmation");
    block.muted(*old);
    auto monitor=owner.reviewMonitor({});
    check(monitor && !owner.confirmMonitor(monitor,false,{}) &&
        !owner.confirmMonitor(monitor,true,{}),"negative monitor answer cannot replay");
    block.muted(*old);
    monitor=owner.reviewMonitor({});
    check(owner.confirmMonitor(monitor,true,{}) && owner.view().phase==OwnerPhase::monitorRequested,
        "independent, valid monitor confirmation; UI only says requested");
    block.audible(*old);
    auto moved=Hal::catalog();
    std::swap(moved.duplex[0],moved.duplex[1]);
    rev=owner.beginRefresh();
    check(owner.acceptCatalog(rev,moved) && owner.view().displayedDevice==2 &&
        hal.activeId==18 && hal.starts==1,"reordered catalog not a retarget");
    auto absent=Hal::catalog();
    absent.duplex.erase(absent.duplex.begin());
    hal.fakeClose=CloseReceipt::failed;
    rev=owner.beginRefresh();
    check(owner.acceptCatalog(rev,absent) && owner.view().phase==OwnerPhase::draining &&
        owner.view().displayedDevice==0 && !owner.view().actualFormatVerified &&
        !owner.reviewConnection({}) && !owner.reviewMonitor({}) &&
        !owner.select(rev,1,2),"missing route and failed close cannot select a replacement");
    block.muted(*old);
    owner.service({});
    check(owner.view().phase==OwnerPhase::draining && hal.activeId==18 && hal.starts==1,
        "retry teardown of the exact old handle only");
    hal.fakeClose=CloseReceipt::closedAndDrained;
    owner.service({});
    check(owner.view().phase==OwnerPhase::blocked && !owner.view().mayReviewConnection &&
        !owner.view().rate && hal.activeId==0 && hal.starts==1,"positive receipt does not auto reconnect");
    block.muted(*old);
    check(owner.select(rev,1,1) && owner.view().rate==44100 && hal.starts==1,
        "new manual candidate remains unarmed");
}

void directStopAndFault() {
    Hal hal;
    DuplexMonitor backend(hal);
    MacDeviceOwner owner(&backend);
    const auto rev=owner.beginRefresh();
    check(owner.acceptCatalog(rev,Hal::catalog()) && owner.select(rev,1,2),"manual start route");
    const auto begin=[&] {
        const auto approval=owner.reviewConnection({});
        check(owner.confirmConnection(approval,true,true,{}),"connect");
        auto capture=hal.callback;
        Buffers blocks;
        blocks.muted(*capture); blocks.muted(*capture);
        owner.service({});
        check(owner.view().phase==OwnerPhase::readyMuted,"ready remains muted");
        return capture;
    };
    auto old=begin();
    auto monitor=owner.reviewMonitor({});
    owner.disconnect();
    check(!owner.confirmMonitor(monitor,true,{}) && owner.view().phase==OwnerPhase::idle &&
          owner.view().mayReviewConnection && hal.starts==1 && !hal.callback,"Stop requires a new review");
    Buffers late;
    late.muted(*old);
    auto next=begin();
    next->fault(RouteFault::disconnected);
    check(owner.view().phase==OwnerPhase::draining && !owner.view().mayReviewMonitor &&
          !owner.view().actualFormatVerified,"off-thread fault immediately gates visible controls");
    owner.service({});
    check(owner.view().phase==OwnerPhase::blocked && owner.view().notice==OwnerNotice::disconnected &&
          !hal.callback && hal.starts==2,"disconnect does not route to a default");
}
void changedWhileReviewing(bool stalled) {
    Hal hal;
    DuplexMonitor backend(hal);
    MacDeviceOwner owner(&backend);
    const auto revision=owner.beginRefresh();
    check(owner.acceptCatalog(revision,Hal::catalog()) && owner.select(revision,1,2) &&
          owner.confirmConnection(owner.reviewConnection({}),true,true,{}),"connect muted for final review");
    auto callback=hal.callback;
    Buffers block;
    block.muted(*callback); block.muted(*callback);
    owner.service({});
    const auto ticket=owner.reviewMonitor({});
    check(ticket && owner.view().phase==OwnerPhase::readyMuted,"monitor review after callback proof");

    // Simulate change between periodic checks, without an event notification.
    if (!stalled) hal.inputChannels=1; // the reviewed input 2 disappeared
    const auto now=stalled?Time{}+DuplexMonitor::proofTimeout:Time{}+std::chrono::milliseconds(5);
    hal.fakeClose=CloseReceipt::unknown;
    check(!owner.confirmMonitor(ticket,true,now),stalled?"stalled callback must not arm":"missing input must not arm");
    check(owner.view().phase==OwnerPhase::draining && !owner.view().actualFormatVerified &&
          !owner.reviewMonitor(now) && !owner.reviewConnection(now),"unknown close keeps both reviews locked");
    block.muted(*callback);
    hal.fakeClose=CloseReceipt::closedAndDrained;
    owner.service(now);
    check(!hal.callback && owner.view().notice==OwnerNotice::routeChanged &&
          owner.view().phase==OwnerPhase::blocked && !owner.confirmMonitor(ticket,true,now) &&
          hal.starts==1,"stale confirmation cannot replay after drain");
    block.muted(*callback);
}
void acquireFailure() {
    Hal hal;
    hal.rejectStart=true; hal.fakeClose=CloseReceipt::unknown;
    DuplexMonitor backend(hal);
    MacDeviceOwner owner(&backend);
    const auto rev=owner.beginRefresh();
    check(owner.acceptCatalog(rev,Hal::catalog()) && owner.select(rev,1,2),"candidate before start failure");
    const auto approval=owner.reviewConnection({});
    check(!owner.confirmConnection(approval,true,true,{}) && owner.view().phase==OwnerPhase::draining &&
        !owner.reviewConnection({}) && !owner.select(rev,2,1),"partially registered failure stays locked");
    Buffers block;
    block.muted(*hal.callback);
    hal.fakeClose=CloseReceipt::closedAndDrained;
    owner.service({});
    check(owner.view().phase==OwnerPhase::blocked && owner.view().mayReviewConnection &&
        !owner.confirmConnection(approval,true,true,{}) && hal.starts==1,"fresh review required after failure");
}
}

int main() try {
    unavailable(); happyAndRevoked(); directStopAndFault(); acquireFailure();
    changedWhileReviewing(false); changedWhileReviewing(true);
    std::puts("PASS mac device owner via injected HAL: exact review, separate monitor, verified format, safe drain; no OS I/O");
    return 0;
} catch(const std::exception& e) {
    std::fprintf(stderr,"%s\n",e.what());
    return 1;
}
