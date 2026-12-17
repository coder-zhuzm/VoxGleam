#include "core/recording/mac_native_rate_input.hpp"
#include <cstdlib>
#include <iostream>
#include <limits>
namespace m=voxgleam::recording::mac_native_rate_input;
namespace {
#define CHECK(e) do { if(!(e)) { std::cerr<<__LINE__<<": "<<#e<<'\n'; std::exit(1); } } while(false)
constexpr m::Epoch epoch=17;
constexpr m::TickScale nanos{1,1};
struct Scenario {m::Selection selection; m::Reading reading;};
Scenario make(unsigned hz=16000,m::Transport kind=m::Transport::bluetooth,unsigned n=1) {
    const m::Format format{double(hz),1,2,n*2,1,n*2,n,16,true,false,false};
    const m::Format client{double(hz),1,3,4,1,4,n,32,true,true,true};
    const m::Route route{10,11,kind,0,4,1,128,double(hz),format,format};
    m::UnitReadback au{10,true,true,true,format,client,{},n};
    for(unsigned i=0;i<n;++i) au.channelMap[i]=static_cast<std::int32_t>(i);
    return {{"exact-uid",9,12,hz,n-1,route},{route,au,double(hz)}};
}
m::Stamp packet(unsigned hz,unsigned i,std::uint64_t first=10000,std::uint64_t host=1000000) {
    return {host+std::uint64_t(i)*25000000,double(first+std::uint64_t(i)*(hz/40)),
            hz/40,true,true,false};
}
void confirmed() {
    for(unsigned hz:{8000,16000,24000,32000}) {
        const auto s=make(hz,hz==32000?m::Transport::usb:m::Transport::bluetooth);
        m::Monitor monitor(epoch,s.selection,s.reading,nanos);
        for(unsigned i=0;i<=20;++i) {
            const auto result=monitor.accept(epoch,packet(hz,i));
            const bool end=i && i%10==0;
            CHECK(result.phase==(end?m::Phase::window:m::Phase::observing));
            CHECK(result.verifiedThrough==(end?10000+i*(hz/40):0));
        }
        CHECK(monitor.fault()==m::Fault::none);
    }
    auto s=make(16000,m::Transport::bluetoothLE,2);
    s.selection.offered.inputDataSource.reset(); s.reading.route.inputDataSource.reset();
    s.selection.offered.clockDomain.reset(); s.reading.route.clockDomain.reset();
    s.reading.measuredRate=16002.; // fractional clock tolerance, not a changed negotiated rate
    m::Monitor monitor(epoch,s.selection,s.reading,{125,3});
    for(unsigned i=0;i<=10;++i) {
        auto input=packet(16000,i,4000,2000000); input.hostTicks=input.hostTicks*3/125;
        const auto result=monitor.accept(epoch,input);
        if(i==10) { CHECK(result.phase==m::Phase::window); CHECK(result.verifiedThrough==8000); }
    }
}
void mismatches() {
    const auto ok=make();
    for(const auto hz:{44100u,48000u,16001u}) {
        const auto s=make(hz);
        CHECK(m::assess(s.selection,s.reading)==m::Fault::invalidSelection);
    }
    const auto wrong=[&](m::Fault fault,auto change) {
        auto s=ok; change(s.selection,s.reading); CHECK(m::assess(s.selection,s.reading)==fault);
    };
    using enum m::Fault;
    wrong(invalidSelection,[](auto& s,auto&){s.offered.physical.rate=48000.;});
    wrong(invalidSelection,[](auto& s,auto&){s.offered.virtualFormat.rate=16000.25;});
    wrong(invalidSelection,[](auto& s,auto&){s.offered.nominalRate=48000.;});
    wrong(invalidSelection,[](auto& s,auto&){s.selectedChannel=1;});
    wrong(invalidSelection,[](auto& s,auto&){s.offered.firstChannel=2;});
    wrong(invalidSelection,[](auto& s,auto&){s.catalog=0;});
    wrong(invalidSelection,[](auto& s,auto&){s.incarnation=0;});
    wrong(invalidSelection,[](auto& s,auto&){s.uid=std::string("a\0b",3);});
    wrong(invalidSelection,[](auto& s,auto&){s.offered.transport=m::Transport::unsupported;});
    wrong(wrongAU,[](auto&,auto& r){r.unit.device++;});
    wrong(wrongAU,[](auto&,auto& r){r.unit.hardwareSide.rate=48000.;});
    wrong(wrongAU,[](auto&,auto& r){r.unit.clientSide.rate=48000.;});
    wrong(wrongAU,[](auto&,auto& r){r.unit.appleAUHAL=false;});
    wrong(wrongAU,[](auto&,auto& r){r.unit.inputEnabled=false;});
    wrong(wrongAU,[](auto&,auto& r){r.unit.outputDisabled=false;});
    wrong(wrongAU,[](auto&,auto& r){r.unit.clientSide.nativeFloat32=false;});
    wrong(mapping,[](auto&,auto& r){r.unit.mapEntries=0;});
    wrong(mapping,[](auto&,auto& r){r.unit.channelMap[0]=-1;});
    wrong(measuredRate,[](auto&,auto& r){r.measuredRate=48000.;});
    wrong(measuredRate,[](auto&,auto& r){r.measuredRate=0.;});
    wrong(measuredRate,[](auto&,auto& r){r.measuredRate=16100.;});
    wrong(measuredRate,[](auto&,auto& r){r.measuredRate=std::numeric_limits<double>::quiet_NaN();});
    auto s=make(16000,m::Transport::usb,2);
    std::swap(s.reading.unit.channelMap[0],s.reading.unit.channelMap[1]);
    CHECK(m::assess(s.selection,s.reading)==mapping);
}
void revocations() {
    const auto s=make();
    using enum m::Fault;
    m::Monitor noRead(epoch,s.selection,{},nanos);
    CHECK(noRead.fault()==unreadable);
    m::Monitor badScale(epoch,s.selection,s.reading,{1,0});
    CHECK(badScale.fault()==invalidSelection);
    m::Monitor events(epoch,s.selection,s.reading,nanos);
    events.changed(epoch+1); events.recheck(epoch+1,{});
    CHECK(events.accept(epoch+1,packet(16000,0)).phase==m::Phase::ignored);
    CHECK(events.accept(epoch,packet(16000,0)).phase==m::Phase::observing);
    events.changed(epoch); events.recheck(epoch,s.reading); // change and return still revokes
    CHECK(events.accept(epoch,packet(16000,1)).phase==m::Phase::rejected);
    CHECK(events.fault()==notification);
    const auto recheck=[&](m::Fault want,auto change) {
        m::Monitor monitor(epoch,s.selection,s.reading,nanos);
        for(unsigned i=0;i<=10;++i) CHECK(monitor.accept(epoch,packet(16000,i)).phase!=m::Phase::rejected);
        auto reading=s.reading; change(reading); monitor.recheck(epoch,reading);
        monitor.recheck(epoch,s.reading);
        CHECK(monitor.fault()==want);
        CHECK(monitor.accept(epoch,packet(16000,11)).phase==m::Phase::rejected);
    };
    recheck(routeChanged,[](auto& r){r.route.inputDataSource.reset();});
    recheck(routeChanged,[](auto& r){r.route.inputDataSource=1;});
    recheck(routeChanged,[](auto& r){r.route.clockDomain=99;});
    recheck(routeChanged,[](auto& r){r.route.stream++;});
    recheck(routeChanged,[](auto& r){r.route.virtualFormat.channels=2;});
    recheck(measuredRate,[](auto& r){r.measuredRate=8000.;});
    const auto clock=[&](m::Fault want,auto change) {
        m::Monitor mon(epoch,s.selection,s.reading,nanos);
        CHECK(mon.accept(epoch,packet(16000,0)).phase==m::Phase::observing);
        auto b=packet(16000,1); change(b);
        CHECK(mon.accept(epoch,b).phase==m::Phase::rejected); CHECK(mon.fault()==want);
    };
    clock(badTimestamp,[](auto& b){b.sampleTimeValid=false;});
    clock(badTimestamp,[](auto& b){b.hostTimeValid=false;});
    clock(badTimestamp,[](auto& b){b.sampleTime+=0.25;});
    clock(badTimestamp,[](auto& b){b.sampleTime=9007199254740992.;});
    clock(badTimestamp,[](auto& b){b.hostTicks=500;});
    clock(badTimestamp,[](auto& b){b.frames=m::maxFrames+1;});
    clock(discontinuity,[](auto& b){b.discontinuity=true;});
    clock(frameGap,[](auto& b){b.sampleTime++;});
    clock(frameGap,[](auto& b){b.sampleTime--;});
    clock(clockRate,[](auto& b){b.hostTicks+=999000000;});

    const auto windows=[&](double measured,auto change) {
        auto truth=s.reading; truth.measuredRate=measured;
        m::Monitor mismatch(epoch,s.selection,truth,nanos);
        for(unsigned i=0;i<=10;++i) {
            auto b=packet(16000,i); change(b,i);
            CHECK(mismatch.accept(epoch,b).phase==(i<10?m::Phase::observing:m::Phase::rejected));
        }
        CHECK(mismatch.fault()==clockRate);
    };
    windows(16000.,[](auto& b,unsigned){b.hostTicks*=2;}); // reported 16k but stamps run at 8k
    windows(16015.,[](auto& b,unsigned i){b.hostTicks+=i*22500;}); // both individually close, disagree
}
}
int main() {
    confirmed(); mismatches(); revocations();
    std::cout<<"PASS 8/16/24/32k pinned AUHAL source and format, measured clock, exact channels, "
              "continuous windows and sticky revocation; no hardware\n";
}
