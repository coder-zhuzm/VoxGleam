#include "core/rack/coreaudio_duplex.hpp"
#include "core/rack/mac_device_owner.hpp"
#include "apps/desktop/mac_rack_refresh_selection.hpp"
#include "apps/desktop/device_timing.hpp"
#include <array>
#include <cstdio>
#include <stdexcept>
#include <thread>

namespace {
using namespace voxgleam::rack;
using namespace voxgleam::rack::core_audio;
using Time = DuplexMonitor::Time;
constexpr auto reviewed=Monitoring::reviewedSoftwareOnly;
void check(bool b,const char* why) { if (!b) throw std::runtime_error(why); }
CallbackControls armed() { CallbackControls c; c.mix.armed=true; return c; }

struct FakeHal final : DuplexHal {
    explicit FakeHal(unsigned rate=48000,unsigned frames=128,Layout layout=Layout::planarFloat32) {
        spec.catalog.summary.status=InventoryStatus::ok;
        spec.catalog.duplex.push_back({"Synthetic duplex",17,rate,frames});
        spec.device={spec.catalog.duplex[0],PhysicalTransport::physical,
                     {rate,frames,2,layout,true},{rate,frames,2,layout,true},
                     true,true,false,true,true};
    }
    Snapshot read(const DuplexCandidate&) noexcept override { ++reads; return spec; }
    Acquisition watch(std::uint32_t device,std::shared_ptr<CycleReceiver> next) noexcept override {
        ++watches;
        if (device!=spec.device.binding.objectId) return Acquisition::rejected;
        if (receiver) return Acquisition::busy;
        receiver=std::move(next); // partial registration is possible on an error
        if (driftOnWatch) spec.device.output.rate=96000;
        if (lostOnWatch) receiver->fault(RouteFault::disconnected);
        return watchResult;
    }
    Acquisition start(std::uint32_t device,const CycleReceiver& owner) noexcept override {
        if (device!=spec.device.binding.objectId || receiver.get()!=&owner) return Acquisition::rejected;
        ++starts;
        return startResult;
    }
    CloseReceipt close(std::uint32_t device,const CycleReceiver& owner) noexcept override {
        if (receiver.get()!=&owner) return CloseReceipt::closedAndDrained;
        if (device!=spec.device.binding.objectId) return CloseReceipt::unknown;
        ++stops;
        if (closeResult==CloseReceipt::closedAndDrained) receiver.reset();
        return closeResult;
    }
    Snapshot spec;
    std::shared_ptr<CycleReceiver> receiver;
    Acquisition watchResult{Acquisition::ok},startResult{Acquisition::ok};
    CloseReceipt closeResult{CloseReceipt::closedAndDrained};
    bool driftOnWatch{},lostOnWatch{};
    unsigned reads{},watches{},starts{},stops{};
};

struct Block {
    explicit Block(DuplexCandidate d,Layout layout)
        : device(d.objectId),n(d.frames),interleaved(layout==Layout::interleavedFloat32) {
        input0.fill(.82f); input1.fill(.27f);
        for (unsigned i=0;i<2*n;i+=2) { mixed[i]=.82f; mixed[i+1]=.27f; }
    }
    Disposition send(CycleReceiver& to,int delta=0,bool timeValid=true,bool aliased=false) {
        out0.fill(.99f); out1.fill(.99f); outLR.fill(.99f);
        tick+=n+delta;
        std::array<InputBuffer,2> in{{{std::span(input0).first(n)},{std::span(input1).first(n)}}};
        std::array<OutputBuffer,2> out{{{std::span(out0).first(n)},{std::span(out1).first(n)}}};
        if (interleaved) {
            in[0].samples=std::span(mixed).first(n*2);
            out[0].samples=std::span(outLR).first(n*2);
        }
        if (aliased) out[0].samples=interleaved?std::span(mixed).first(2*n):std::span(input0).first(n);
        return to.cycle({device,std::span(in).first(interleaved?1:2),std::span(out).first(interleaved?1:2),
                         tick,tick+628.25,timeValid});
    }
    void silent(CycleReceiver& to) {
        check(send(to)==Disposition::silence,"expected silence");
        if (interleaved) {
            for (unsigned i=0;i<n*2;++i) check(outLR[i]==0,"interleaved zero");
        } else {
            for (unsigned i=0;i<n;++i) check(out0[i]==0 && out1[i]==0,"planar zero");
        }
    }
    void audible(CycleReceiver& to) {
        check(send(to)==Disposition::written && send(to)==Disposition::written,"software monitoring");
        const auto l=interleaved?outLR[2*n-2]:out0[n-1];
        const auto r=interleaved?outLR[2*n-1]:out1[n-1];
        check(std::abs(l-.27f)<.0001f && l==r,"physical second input, no downmix, centered stereo");
    }
    std::uint32_t device;
    unsigned n;
    bool interleaved;
    double tick{};
    std::array<float,512> input0{},input1{},mixed{},out0{},out1{},outLR{};
};

void consent() {
    FakeHal hal;
    DuplexMonitor owner(hal);
    const auto choice=hal.spec.device.binding;
    check(owner.state()==StreamState::idle && !hal.reads,"construction does no HAL work");
    check(!owner.connect(choice,1,false,reviewed,{}) &&
          !owner.connect(choice,1,true,Monitoring::unknown,{}) &&
          !owner.connect(choice,1,true,Monitoring::hardwareDirect,{}) && !hal.reads,"explicit monitoring review required");
    const auto original=hal.spec;
    const auto reject=[&](auto modify) {
        hal.spec=original;
        modify(hal.spec);
        check(!owner.connect(choice,1,true,reviewed,{}) && !hal.watches && !hal.starts,"invalid facts cannot acquire");
    };
    reject([](auto& s){s.device.hasExistingMicPermission=false;});
    reject([](auto& s){s.device.alive=false;});
    reject([](auto& s){s.device.busy=true;});
    reject([](auto& s){s.device.singleDuplexPath=false;});
    reject([](auto& s){s.device.fixedPeriod=false;});
    reject([](auto& s){s.device.transport=PhysicalTransport::aggregate;});
    reject([](auto& s){s.device.transport=PhysicalTransport::virtualDevice;});
    reject([](auto& s){s.device.output.exactNativeFloat32=false;});
    reject([](auto& s){s.device.output.frames=256;});
    reject([](auto& s){s.device.input.channels=1;});
    reject([](auto& s){s.device.output.channels=3;});
    reject([](auto& s){s.device.output.layout=Layout::interleavedFloat32;});
    reject([](auto& s){s.catalog.duplex.push_back(s.catalog.duplex.front());});
    reject([](auto& s){s.catalog.duplex[0].uid="Different UID, same runtime ID";});
    reject([](auto& s){s.catalog.duplex[0].objectId=98;});
    reject([](auto& s){s.device.binding.uid="Fresh catalog mismatch";});
    hal.spec=original;
    hal.driftOnWatch=true;
    check(!owner.connect(choice,1,true,reviewed,{}) && hal.watches==1 && !hal.starts &&
          hal.stops==1 && !hal.receiver,"format drift during listener registration never opens");
    hal.spec=original; hal.driftOnWatch=false; hal.lostOnWatch=true;
    check(!owner.connect(choice,1,true,reviewed,{}) && !hal.starts && hal.stops==2 &&
          !hal.receiver,"listener reports disconnect before start");
    hal.lostOnWatch=false; hal.watchResult=Acquisition::rejected;
    check(!owner.connect(choice,1,true,reviewed,{}) && !hal.starts && hal.stops==3 &&
          !hal.receiver,"partial registration gets closed");
    hal.watchResult=Acquisition::ok; hal.startResult=Acquisition::busy;
    check(!owner.connect(choice,1,true,reviewed,{}) && hal.starts==1 && hal.stops==4 &&
          !hal.receiver,"busy start closes only its own receiver");
}

void matrix(unsigned rate,unsigned frames,Layout layout) {
    FakeHal hal(rate,frames,layout);
    DuplexMonitor owner(hal);
    const auto choice=hal.spec.device.binding;
    const auto start=Time{};
    const auto id=owner.connect(choice,1,true,reviewed,start);
    check(id && hal.starts==1 && owner.state()==StreamState::opening,"opened but not yet proven");
    check(!owner.publish(id,armed()),"cannot arm before proof");
    auto first=hal.receiver;
    Block samples(choice,layout);
    samples.silent(*first);
    check(owner.service(start)==StreamState::opening,"one cycle insufficient");
    samples.silent(*first);
    check(owner.service(start)==StreamState::live,"two observed periods, exact facts");
    samples.silent(*first);
    check(owner.publish(id,armed()),"independent explicit arm");
    samples.audible(*first);
    first->fault(RouteFault::disconnected);
    hal.closeResult=CloseReceipt::failed;
    check(owner.service(start)==StreamState::disconnected &&
          !owner.connect(choice,1,true,reviewed,start) && !owner.publish(id,armed()) &&
          hal.watches==1,"failed close retains quarantined route");
    samples.silent(*first);
    DuplexMonitor other(hal);
    check(!other.connect(choice,1,true,reviewed,start) && hal.receiver==first && hal.starts==1 &&
          hal.stops==1,"registration collision cannot close another owner");
    hal.closeResult=CloseReceipt::closedAndDrained;
    check(owner.service(start)==StreamState::disconnected && owner.state()==StreamState::idle,"positive drain");
    const auto id2=owner.connect(choice,1,true,reviewed,start);
    check(id2 && id2!=id && !owner.publish(id,armed()),"replacement cannot be armed with stale lease");
    auto second=hal.receiver;
    samples.silent(*second); samples.silent(*second);
    check(owner.service(start)==StreamState::live && owner.publish(id2,armed()),"new proof and arm");
    first->fault(RouteFault::changed);
    Block stale(choice,layout);
    stale.silent(*first);
    samples.audible(*second);
    hal.spec.device.hasExistingMicPermission=false;
    check(owner.service(start)==StreamState::changed && owner.state()==StreamState::idle,"permission loss stops");
    samples.silent(*second);
}

void faults() {
    FakeHal hal;
    DuplexMonitor owner(hal);
    const auto d=hal.spec.device.binding;
    const auto fresh=[&] {
        check(owner.connect(d,1,true,reviewed,{}),"open");
        return hal.receiver;
    };
    auto r=fresh();
    check(owner.service(Time{}+DuplexMonitor::proofTimeout)==StreamState::changed && !hal.receiver,
          "no callbacks -> timeout and drain");
    r=fresh();
    Block block(d,Layout::planarFloat32);
    block.device=99;
    check(block.send(*r)==Disposition::discard && block.out0[0]==.99f,"wrong device buffer untouched");
    check(owner.service({})==StreamState::changed,"wrong callback revokes");
    block.device=d.objectId;
    r=fresh(); block.silent(*r);
    check(block.send(*r,1)==Disposition::silence && owner.service({})==StreamState::changed,
          "clock discontinuity closes");
    r=fresh();
    check(block.send(*r,0,false)==Disposition::silence && owner.service({})==StreamState::changed,
          "no timing evidence stays silent");
    r=fresh();
    check(block.send(*r,0,true,true)==Disposition::discard && block.input0[0]==.82f &&
          owner.service({})==StreamState::changed,"aliased native buffer dropped");
    r=fresh(); --block.n;
    check(block.send(*r)==Disposition::discard && block.out0[0]==.99f &&
          owner.service({})==StreamState::changed,"wrong buffer size not touched");
    ++block.n; r=fresh();
    block.silent(*r); block.silent(*r);
    check(owner.service({})==StreamState::live && owner.service(Time{}+DuplexMonitor::proofTimeout)==StreamState::changed,
          "watchdog closes established stream with stalled callbacks");
    r=fresh(); block.silent(*r); block.silent(*r);
    hal.spec.catalog.duplex[0].uid="Replaced";
    check(owner.service({})==StreamState::changed && !hal.receiver,"stale proof after UID change rejected");
}

void refreshVisibleChoice() {
    using desktop::mac_rack_device::RefreshSelection;
    FakeHal hal;
    DuplexMonitor backend(hal);
    MacDeviceOwner owner(&backend);
    const auto exact=hal.spec.device.binding;
    const DuplexCandidate other{"Another device",18,44100,256};
    auto rev=owner.beginRefresh();
    check(owner.acceptCatalog(rev,hal.spec.catalog) && owner.select(rev,1,2),"explicit mic slot 2");
    const auto oldConfirmation=owner.reviewConnection({});
    const auto old=rev;
    const auto same=RefreshSelection::capture(owner,old,1,2);
    const auto mismatchedMic=RefreshSelection::capture(owner,old,1,1);
    const auto mismatchedDevice=RefreshSelection::capture(owner,old,2,2);
    const auto unknownSelection=RefreshSelection::capture(owner,old,0,0);

    // An unrelated endpoint appears at the previous ordinal. Keep the exact
    // hardware identity at its new row, never the new device in the old row.
    hal.spec.catalog.duplex.insert(hal.spec.catalog.duplex.begin(),other);
    rev=owner.beginRefresh();
    check(!same.retainedOrdinal(owner,old,2) && !same.retainedOrdinal(owner,rev,2) &&
          !owner.acceptCatalog(old,hal.spec.catalog),"pending refresh and stale replies cannot restore");
    check(owner.acceptCatalog(rev,hal.spec.catalog) && same.retainedOrdinal(owner,rev,2)==2 &&
          owner.view().physicalInput==2 && !hal.reads && !hal.starts,
          "new catalog keeps exact reviewed endpoint and slot without I/O");
    check(!same.retainedOrdinal(owner,old,2) && !same.retainedOrdinal(owner,rev,1) &&
          !mismatchedMic.retainedOrdinal(owner,rev,2) && !mismatchedDevice.retainedOrdinal(owner,rev,2) &&
          !unknownSelection.retainedOrdinal(owner,rev,2),
          "stale or invisible row and unconfirmed UI choices must not inherit a new gate");
    check(!owner.confirmConnection(oldConfirmation,true,true,{}) && !hal.reads &&
          !owner.select(old,1,2),"refresh clears old explicit confirmation and selection token");

    // The inventory has no live mic count or capture grant. In the gap
    // before explicit connect the exact same displayed row can still become
    // occupied, lose permission or lose the selected physical input.
    const auto valid=hal.spec.device;
    hal.spec.device.busy=true;
    check(!owner.confirmConnection(owner.reviewConnection({}),true,true,{}) && !hal.watches,"busy route never acquired");
    hal.spec.device=valid; hal.spec.device.hasExistingMicPermission=false;
    check(!owner.confirmConnection(owner.reviewConnection({}),true,true,{}) && !hal.watches,"denied route never acquired");
    hal.spec.device=valid; hal.spec.device.input.channels=1;
    check(!owner.confirmConnection(owner.reviewConnection({}),true,true,{}) && !hal.watches,"vanished mic slot never acquired");
    hal.spec.device=valid;
    check(owner.confirmConnection(owner.reviewConnection({}),true,true,{}) &&
          hal.starts==1 && owner.view().phase==OwnerPhase::opening &&
          hal.spec.device.binding==exact && hal.receiver,"fresh confirmation still starts exact route muted");
    const auto whileActive=RefreshSelection::capture(owner,rev,2,2);
    owner.disconnect();
    const auto staleShown=RefreshSelection::capture(owner,old,2,2);
    const auto current=RefreshSelection::capture(owner,rev,2,2);
    rev=owner.beginRefresh();
    check(owner.acceptCatalog(rev,hal.spec.catalog) && current.retainedOrdinal(owner,rev,2)==2 &&
          !whileActive.retainedOrdinal(owner,rev,2) && !staleShown.retainedOrdinal(owner,rev,2),
          "only the stopped current UI revision can retain an unchanged route");

    for (unsigned change=0;change<6;++change) {
        rev=owner.beginRefresh();
        check(owner.acceptCatalog(rev,hal.spec.catalog) && owner.select(rev,2,2),"reselect original same device");
        const auto shown=RefreshSelection::capture(owner,rev,2,2);
        auto changed=hal.spec.catalog;
        if (change==0) changed.duplex[1].uid="Replacement with reused ordinal";
        if (change==1) changed.duplex[1].objectId=19;
        if (change==2) changed.duplex[1].frames=256;
        if (change==3) changed.duplex.push_back(exact); // same UID ambiguous
        if (change==4) changed.duplex.pop_back();
        if (change==5) changed.summary.status=InventoryStatus::failed;
        rev=owner.beginRefresh();
        check(owner.acceptCatalog(rev,changed) && !shown.retainedOrdinal(owner,rev,changed.duplex.size()) &&
              !owner.reviewConnection({}) && hal.starts==1,"unverified route requires explicit re-selection");
    }
}

void realCallbackEvidence() {
    using namespace std::chrono_literals;
    namespace timing=desktop::device_timing;
    FakeHal hal;
    DuplexMonitor owner(hal);
    const auto d=hal.spec.device.binding;
    const Time t{};
    const auto estimateAt=[&](Time now) {
        return timing::estimate({timing::Source::coreAudioVerifiedBlock,d.rate,d.frames,1,
            owner.callbackEvidenceNotBefore()},1,now);
    };
    const auto lease=owner.connect(d,1,true,reviewed,t);
    check(lease && !owner.callbackEvidenceNotBefore() && owner.service(t+50ms)==StreamState::opening,
          "connecting and property polling do not report a callback");
    auto old=hal.receiver;
    Block b(d,Layout::planarFloat32);
    b.silent(*old);
    check(owner.service(t+100ms)==StreamState::opening && !owner.callbackEvidenceNotBefore(),
          "one callback cannot prove format");
    b.silent(*old);
    check(owner.service(t+200ms)==StreamState::live && owner.callbackEvidenceNotBefore()==t+100ms &&
          estimateAt(t+200ms).has_value(),"new proof uses conservative preceding sample, not UI poll time");
    for (const auto poll : {400ms,700ms,995ms,1099ms})
        check(owner.service(t+poll)==StreamState::live && owner.callbackEvidenceNotBefore()==t+100ms &&
              estimateAt(t+poll).has_value(),"plain owner polls cannot advance evidence");
    check(owner.service(t+1100ms)==StreamState::live && !estimateAt(t+1100ms),
          "verified format label expires before the two-second teardown watchdog");
    b.silent(*old);
    check(owner.service(t+1200ms)==StreamState::live && owner.callbackEvidenceNotBefore()==t+1100ms &&
          estimateAt(t+1200ms).has_value(),"real callback progress can refresh the estimate");
    old->fault(RouteFault::disconnected);
    hal.closeResult=CloseReceipt::unknown;
    check(!owner.callbackEvidenceNotBefore() && owner.service(t+1201ms)==StreamState::disconnected &&
          !estimateAt(t+1201ms),"invalidated callback suppresses estimate even while close is uncertain");
    hal.closeResult=CloseReceipt::closedAndDrained;
    check(owner.service(t+1202ms)==StreamState::disconnected && !owner.callbackEvidenceNotBefore(),
          "positive release has no inherited proof");

    const auto replacement=owner.connect(d,1,true,reviewed,t+2s);
    check(replacement && replacement!=lease && !owner.callbackEvidenceNotBefore(),"new lease starts with no evidence");
    b.silent(*old); b.silent(*old);
    check(owner.service(t+2100ms)==StreamState::opening && !owner.callbackEvidenceNotBefore(),
          "old callbacks cannot prove replacement format");

    // If the owner has not sampled for >1 s, the first observation can
    // confirm format but must not imply the old ticks happened recently.
    Block fresh(d,Layout::planarFloat32);
    fresh.silent(*hal.receiver); fresh.silent(*hal.receiver);
    check(owner.service(t+3200ms)==StreamState::live && owner.callbackEvidenceNotBefore()==t+2100ms &&
          !estimateAt(t+3200ms),"delayed polling must not date an unobserved callback as current");
    fresh.silent(*hal.receiver);
    check(owner.service(t+3300ms)==StreamState::live && estimateAt(t+3300ms).has_value(),
          "a new bounded observation restores the estimate");
    (void)owner.stop();
    check(!owner.callbackEvidenceNotBefore(),"Stop clears the published evidence");
}

void concurrentRevocation() {
    FakeHal hal;
    DuplexMonitor owner(hal);
    const auto choice=hal.spec.device.binding;
    const auto id=owner.connect(choice,1,true,reviewed,{});
    check(id!=0,"explicit concurrent-test open");
    auto receiver=hal.receiver;
    Block block(choice,Layout::planarFloat32);
    block.silent(*receiver); block.silent(*receiver);
    check(owner.service({})==StreamState::live && owner.publish(id,armed()),"proof and arm");
    hal.closeResult=CloseReceipt::failed;
    std::atomic<bool> entered{false},revoked{false},clean{true};
    std::jthread io([&] {
        while (!revoked.load(std::memory_order_acquire)) {
            (void)block.send(*receiver);
            entered.store(true,std::memory_order_release);
        }
        for (unsigned i=0;i<64;++i)
            if (block.send(*receiver)!=Disposition::silence || block.out0[0]!=0 || block.out1[127]!=0)
                clean.store(false,std::memory_order_relaxed);
    });
    while (!entered.load(std::memory_order_acquire)) std::this_thread::yield();
    receiver->fault(RouteFault::disconnected);
    const bool quarantined=owner.service({})==StreamState::disconnected && !owner.publish(id,armed());
    revoked.store(true,std::memory_order_release);
    io.join();
    check(quarantined && clean.load(),"concurrent revoke mutes all 64 trailing blocks");
    hal.closeResult=CloseReceipt::closedAndDrained;
    check(owner.service({})==StreamState::disconnected && !hal.receiver,"joined driver drains");
}

void destructionWhileUndrained() {
    FakeHal hal;
    const auto choice=hal.spec.device.binding;
    {
        DuplexMonitor owner(hal);
        check(owner.connect(choice,1,true,reviewed,{}),"explicit connect");
        hal.closeResult=CloseReceipt::unknown;
    }
    check(bool(hal.receiver),"quarantined callback survives owner");
    Block block(choice,Layout::planarFloat32);
    block.silent(*hal.receiver);
    const auto r=hal.receiver;
    hal.closeResult=CloseReceipt::closedAndDrained;
    check(hal.close(choice.objectId,*r)==CloseReceipt::closedAndDrained,"late explicit drain");
    block.silent(*r);
}
}

int main() try {
    consent();
    for (unsigned hz:{44100U,48000U}) for (unsigned n:{128U,256U})
        for (Layout shape:{Layout::planarFloat32,Layout::interleavedFloat32}) matrix(hz,n,shape);
    faults();
    refreshVisibleChoice();
    realCallbackEvidence();
    concurrentRevocation();
    destructionWhileUndrained();
    std::puts("PASS injected duplex HAL: eight matrices, exact consent/format/refresh, callback proof/timing/freshness, quarantine + 64 late blocks; no Core Audio streams");
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr,"%s\n",e.what());
    return 1;
}
