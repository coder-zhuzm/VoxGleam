// Deterministic fake driver + real RAW writer. No native Entry Point calls.
#include "core/recording/windows_input_transport.hpp"
#include <fstream>
#include <iostream>
#include <iterator>
#include <random>
#include <stdexcept>
#include <string>

namespace {
using namespace voxgleam::recording;
using namespace windows_input_transport;
namespace fs=std::filesystem;
void need(bool x,const char* why){if(!x) throw std::runtime_error(why);}
struct Temp {
    fs::path path;
    Temp() {
        const auto parent=fs::canonical(fs::temp_directory_path());
        std::random_device number;
        for(unsigned i=0;i<10;++i) {
            auto p=parent/("voxgleam-in-transport-"+std::to_string(number()));
            if(fs::create_directory(p)) {path=std::move(p); return;}
        }
        throw std::runtime_error("test fixture directory");
    }
    ~Temp(){if(!path.empty()) {std::error_code ignored; fs::remove_all(path,ignored);}}
};
unsigned le(const std::vector<unsigned char>& b,std::size_t i,unsigned n) {
    unsigned out=0;
    for(unsigned j=0;j<n;++j) out|=unsigned(b.at(i+j))<<(8*j);
    return out;
}
const std::array identities{act::InterfaceRow{L"capture-exact-fake",act::Source::exactActiveCaptureInterface}};
constexpr Id generation=4,incarnation=5,confirmed=7;
constexpr raw::Choice input{13,incarnation,generation,48000,2,1};
constexpr wf::NativeFormat floatFormat{48000,2,8,true};
constexpr std::uint64_t origin=(std::uint64_t{1}<<35)+100;
constexpr std::array<float,4> frames{.25f,.5f,.125f,-.5f};

struct Fake final : Port {
    explicit Fake(Control& c):Port(Synthetic::pathOnlyFixture),control(c) {trace.reserve(256);}
    Control& control;
    AuthorizedIdentity exact{L"capture-exact-fake",confirmed,generation,incarnation,true,true};
    wf::Access grant=wf::Access::allowed;
    wf::NativeFormat format=floatFormat;
    std::string trace;
    unsigned acquired{},released{},idleTicks{};
    bool stopOnThird=true,stopFirst{},stopAfterFirst{},failPrepare{},failStart{},failRelease{},uncertainClose{},
         noPackets{},dropAfterBorrow{},permissionLossAfterClose{},badStamp{},noisy{};
    bool borrowed{},closed{},misorder{};
    Traffic forcedPacket=Traffic::packet,forcedStart=Traffic::ready;
    AuthorizedIdentity identity() const noexcept override {return exact;}
    wf::Access permission() const noexcept override {return grant;}
    wf::NativeFormat inspect() noexcept override {trace+='I'; return format;}
    Traffic prepare() noexcept override {trace+='P'; return failPrepare?Traffic::faulty:Traffic::ready;}
    Traffic start() noexcept override {
        trace+='S'; if(stopFirst) control.stop();
        return failStart?Traffic::faulty:forcedStart;
    }
    Traffic wait() noexcept override {
        if (stopAfterFirst && acquired) control.stop();
        if (noPackets || (stopAfterFirst && acquired)) {++idleTicks; return Traffic::idle;}
        return Traffic::ready;
    }
    Traffic packet(wf::PacketView& out) noexcept override {
        if (forcedPacket!=Traffic::packet) return forcedPacket;
        if (stopAfterFirst && acquired) return Traffic::idle;
        if (borrowed || closed) misorder=true;
        trace+='G'; borrowed=true;
        const auto first=origin+acquired*2;
        out=acquired==1?wf::PacketView{{},2,first,true,false,true}:
             wf::PacketView{std::as_bytes(std::span(frames)),2,first,!(badStamp&&acquired==0),false,false};
        ++acquired;
        if (stopOnThird && acquired==3) control.stop(); // after native borrow
        if (dropAfterBorrow) grant=wf::Access::denied;
        if (noisy) out.discontinuity=true;
        return Traffic::packet;
    }
    bool release() noexcept override {
        if (!borrowed) misorder=true;
        trace+='R'; ++released;
        if (failRelease) return false; // cannot attest whether the buffer was returned
        borrowed=false;
        return true;
    }
    raw::Drain closeAndDrain() noexcept override {
        trace+='C'; closed=true;
        if (permissionLossAfterClose) grant=wf::Access::unknown;
        return borrowed || uncertainClose?raw::Drain::unknown:raw::Drain::closedAndDrained;
    }
};

// No driver/route/permission needed. One selected plane is the source for
// both taps; equality of frame counts by itself would not catch a swapped lane.
void checkSelectedSource() {
    auto scratch=std::make_unique<wf::PacketScratch>();
    std::array<float,6> data{.875f,.25f,-.75f,-.375f,.0625f,.5f};
    const auto bytes=std::as_bytes(std::span{data});
    wf::PacketView src{bytes,3,origin,true,false,false};
    const auto rd=scratch->project(input,floatFormat,src);
    need(rd.selected && rd.selected->firstFrame==origin && rd.rawPacket.firstFrame==origin &&
         rd.rawPacket.input==input.input && rd.rawPacket.incarnation==input.incarnation &&
         rd.rawPacket.capture.size()==2 && rd.selected->mono.size()==3 &&
         rd.selected->mono.data()==rd.rawPacket.capture[1].data(),"selected lane/clock from single block");
    data.fill(-1.f); // native borrow can end without changing this scratch copy
    need(rd.selected->mono[0]==.25f && rd.selected->mono[1]==-.375f && rd.selected->mono[2]==.5f &&
         rd.rawPacket.capture[0][0]==.875f,"choose the physical channel, do not mix or retain driver storage");
    data={.875f,.25f,-.75f,-.375f,.0625f,.5f};
    auto left=input; left.monoChannel=0;
    const auto l=scratch->project(left,floatFormat,src);
    need(l.selected && l.selected->mono.data()==l.rawPacket.capture[0].data() &&
         l.selected->mono[0]==.875f && l.selected->mono[1]==-.75f,"selected left source is not right");
    const auto z=scratch->project(input,floatFormat,{{},2,origin+3,true,false,true});
    need(z.selected && z.selected->firstFrame==origin+3 && z.selected->mono.size()==2 &&
         z.selected->mono[0]==0.f && z.selected->mono[1]==0.f && z.rawPacket.capture[0][0]==0.f,
         "silent packet needs no pointer or payload, and stale samples must not leak");
    const auto missing=scratch->project(input,floatFormat,{bytes,3,origin+5,false,false,false});
    need(!missing.selected && !missing.rawPacket.timeKnown && missing.rawPacket.capture[1].empty(),
         "unknown stamp does not expose prior samples");
    const auto gap=scratch->project(input,floatFormat,{bytes,3,origin+5,true,true,false});
    need(!gap.selected && gap.rawPacket.discontinuity && gap.rawPacket.capture[1].empty(),"discontinuity rejected");
    need(!scratch->project(input,floatFormat,{bytes.first(4),3,origin,true,false,false}).selected,
         "truncated data not eligible");
    need(!scratch->project(input,floatFormat,{{},0,origin,true,false,true}).selected,"empty packet");
    need(!scratch->project(input,floatFormat,{{},StemTake::maxFrames+1,origin,true,false,true}).selected,
         "oversize silent packet also rejected");
    need(!scratch->project(input,floatFormat,{bytes,3,UINT64_MAX-2,true,false,false}).selected &&
         scratch->project(input,floatFormat,{bytes,3,UINT64_MAX-3,true,false,false}).selected,
         "half-open source interval must fit in uint64");
    auto bad=input; bad.monoChannel=bad.channels;
    need(!scratch->project(bad,floatFormat,src).selected,"no channel fallback");
    auto mismatched=floatFormat; mismatched.bytesPerFrame=4;
    need(!scratch->project(input,mismatched,src).selected,"bad native frame stride");
    std::cout<<"PASS same-packet selected mono, 64-bit frame interval, channel contrast, silent null payload and malformed inputs\n";
}

void checkGuard(const act::Target& target,const fs::path& dest) {
    raw::Take take;
    Start req{target,input,dest,confirmed,true};
    Control offControl;
    Fake off(offControl);
    auto blocked=std::make_unique<Transport>();
    need(blocked->run(req,offControl,off,take).status==Status::blocked && off.trace.empty(),"default activates");
    auto armed=std::make_unique<Transport>(true);
    Control noClick;
    Fake noClickDriver(noClick);
    req.explicitStart=false;
    need(armed->run(req,noClick,noClickDriver,take).status==Status::missingStart && noClickDriver.trace.empty(),
         "consent wasn't a record click");
    req.explicitStart=true;
    Control noGrant;
    Fake noGrantDriver(noGrant);
    noGrantDriver.grant=wf::Access::unknown;
    need(armed->run(req,noGrant,noGrantDriver,take).status==Status::denied && noGrantDriver.trace.empty(),"unknown privacy");
    Control other;
    Fake wrong(other);
    wrong.exact.incarnation++;
    need(armed->run(req,other,wrong,take).status==Status::stale && wrong.trace.empty(),"stale incarnation");
    Control render;
    Fake otherFlow(render);
    otherFlow.exact.captureOnly=false;
    need(armed->run(req,render,otherFlow,take).status==Status::stale && otherFlow.trace.empty(),"render proof");
    Control fallback;
    Fake unrelated(fallback);
    unrelated.exact.exactInterface=L"other-fake";
    need(armed->run(req,fallback,unrelated,take).status==Status::stale && unrelated.trace.empty(),"wrong exact endpoint");
    Control cfg;
    Fake unsupported(cfg);
    unsupported.format.rate=44100;
    need(armed->run(req,cfg,unsupported,take).status==Status::badFormat && unsupported.trace=="I","no sample rate fallback");
    Control badPath;
    Fake unwritable(badPath);
    const Start unsafe{target,input,"relative-take",confirmed,true};
    need(armed->run(unsafe,badPath,unwritable,take).status==Status::writerFailure && unwritable.trace.empty(),
         "unsafe directory before native calls");
}
}

int main() try {
    checkSelectedSource();
    Temp tmp;
    act::InterfaceDirectory scope(identities);
    const auto target=scope.choose(1);
    need(target.has_value(),"explicit capture fixture target");
    checkGuard(*target,tmp.path/"preflight");

    auto active=std::make_unique<Transport>(true);
    raw::Take writer;
    const auto dest=tmp.path/"genuine-mono";
    const Start req{*target,input,dest,confirmed,true};
    Control start;
    Fake native(start);
    const auto ok=active->run(req,start,native,writer);
    need(ok.status==Status::saved && ok.file && ok.file->firstFrame==origin && ok.file->endFrame==origin+4 &&
         native.trace=="IPSGRGRGRC" && native.released==3 && !native.borrowed && !native.misorder,
         "Start/Get/Release/Stop boundary/Close order");
    std::ifstream f(dest/"raw.wav",std::ios::binary);
    const std::vector<unsigned char> rawWav{std::istreambuf_iterator<char>(f),{}};
    need(rawWav.size()==56 && le(rawWav,22,2)==1 && le(rawWav,24,4)==48000 && le(rawWav,34,2)==24 &&
         le(rawWav,44,3)==0x400000u && le(rawWav,47,3)==0xc00000u &&
         le(rawWav,50,3)==0 && le(rawWav,53,3)==0 &&
         std::distance(fs::directory_iterator(dest),fs::directory_iterator{})==1,
         "selected raw samples, silence flags, PCM24, no wet/render files");
    need(active->run(req,start,native,writer).status==Status::missingStart && native.trace=="IPSGRGRGRC",
         "single use Start");

    const auto fail=[&](const char* suffix,Status wanted,auto setup) {
        const auto path=tmp.path/suffix;
        const Start inputReq{*target,input,path,confirmed,true};
        Control control;
        Fake port(control);
        setup(port);
        auto transport=std::make_unique<Transport>(true);
        raw::Take take;
        const auto result=transport->run(inputReq,control,port,take);
        need(result.status==wanted && !result.file && !fs::exists(path) &&
             port.acquired==port.released && !port.misorder,suffix);
        if (wanted==Status::quarantined) {
            need(result.retainedLease && !take.close(result.retainedLease,raw::Drain::unknown),"quarantine retained");
            Control secondClick;
            Fake other(secondClick);
            const auto refused=transport->run(inputReq,secondClick,other,take);
            need(refused.status==Status::quarantined && other.trace.empty() && !other.closed,"quarantine retry");
        }
    };
    fail("denied-packet",Status::permissionLost,[](Fake& d){d.dropAfterBorrow=true;});
    fail("broken-clock",Status::packetFault,[](Fake& d){d.badStamp=true;});
    fail("discontinuity",Status::packetFault,[](Fake& d){d.noisy=true;});
    fail("devices-lost",Status::stale,[](Fake& d){d.forcedPacket=Traffic::deviceLost;});
    fail("ordinary-sink-failure",Status::driverFailure,[](Fake& d){d.failPrepare=true;});
    fail("start-failure",Status::driverFailure,[](Fake& d){d.failStart=true;});
    fail("privacy-denied-by-driver",Status::permissionLost,[](Fake& d){d.forcedStart=Traffic::denied;});
    fail("no-input",Status::noBoundary,[](Fake& d){d.noPackets=true;});
    fail("stop-without-packet",Status::noBoundary,[](Fake& d){d.stopAfterFirst=true;});
    fail("stop-before-first",Status::empty,[](Fake& d){d.stopFirst=true;});
    fail("lost-grant-before-commit",Status::permissionLost,[](Fake& d){d.permissionLossAfterClose=true;});
    fail("release-unknown",Status::quarantined,[](Fake& d){d.failRelease=true;});
    fail("reset-unknown",Status::quarantined,[](Fake& d){d.uncertainClose=true;});
    scope.revoke();
    Control offline;
    Fake unbound(offline);
    need(active->run(req,offline,unbound,writer).status==Status::stale && unbound.trace.empty(),"revoked scope");
    std::cout<<"PASS capture-only Start, trusted identity/access, mono PCM24, Release order, exact Stop boundary, permission/device/packet faults, no tentative WAV, shutdown quarantine\n";
} catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
