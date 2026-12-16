#include "apps/output-page-lab/simulation.hpp"
#include "core/routing/independent_output.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace lab=voxgleam::output_lab;
namespace rt=voxgleam::routing;
namespace p=rt::output_page;
namespace x=rt::external_sink;
namespace rack=voxgleam::rack;
namespace rec=voxgleam::recording;
namespace fs=std::filesystem;

namespace {
using Bytes=std::vector<unsigned char>;
constexpr rec::Tracks rawOnly{true,false,false,false};
constexpr rack::Id topology=13;
void check(bool ok,const char* what) {if(!ok) throw std::runtime_error(what);}

// Scoped by process, not machine. The application fixture keeps using its
// real temp lookup, and is prevented from writing outside this new root.
struct Sandbox {
    fs::path path;
    Sandbox() {
        std::random_device rnd;
        auto parent=fs::temp_directory_path();
        for (unsigned i=0;i<5;++i) {
            auto proposed=parent/("vg-clock-matrix-"+std::to_string(rnd())+"-"+std::to_string(rnd()));
            if(fs::create_directory(proposed)) {path=std::move(proposed); break;}
        }
        check(!path.empty(),"reserve software-only temp");
        try {
#ifdef _WIN32
            for(const auto* key:{L"TMP",L"TEMP",L"TMPDIR",L"TEMPDIR"})
                check(::SetEnvironmentVariableW(key,path.c_str())!=0,"isolate test-process temp");
#else
            for(const auto* key:{"TMP","TEMP","TMPDIR","TEMPDIR"})
                check(::setenv(key,path.c_str(),1)==0,"isolate test-process temp");
#endif
            check(fs::equivalent(path,fs::temp_directory_path()),"temp implementation ignored test sandbox");
        } catch(...) {clear(); throw;}
    }
    ~Sandbox() {clear();}
    Sandbox(const Sandbox&)=delete;
    Sandbox& operator=(const Sandbox&)=delete;
    void clear() noexcept {std::error_code e; if(!path.empty()) fs::remove_all(path,e);}
};
Bytes read(const fs::path& file) {
    std::ifstream f(file,std::ios::binary);
    check(bool(f),"expected PCM24 fixture file");
    auto out=Bytes{std::istreambuf_iterator<char>(f),std::istreambuf_iterator<char>()};
    check(!f.bad(),"read PCM24 fixture");
    return out;
}
void chars(Bytes& out,const char* key) {
    for(unsigned i=0;i<4;++i) out.push_back(static_cast<unsigned char>(key[i]));
}
void le(Bytes& out,std::uint32_t value,unsigned bytes) {
    for(unsigned i=0;i<bytes;++i) out.push_back(static_cast<unsigned char>((value>>(8*i))&255u));
}
template<class Model>
Bytes expectedRaw(unsigned rate,std::uint64_t frames,Model sample) {
    const auto size=static_cast<std::uint32_t>(frames*3);
    check(frames>0 && size/3==frames,"bounded software take");
    Bytes out;
    out.reserve(44+size+(size&1u));
    chars(out,"RIFF"); le(out,36+size+(size&1u),4); chars(out,"WAVE");
    chars(out,"fmt "); le(out,16,4); le(out,1,2); le(out,1,2);
    le(out,rate,4); le(out,3*rate,4); le(out,3,2); le(out,24,2);
    chars(out,"data"); le(out,size,4);
    for(std::uint64_t i=0;i<frames;++i) le(out,static_cast<std::uint32_t>(sample(i)),3);
    if(size&1u) out.push_back(0);
    return out;
}
bool approxPeak(float a,float b) noexcept {return std::abs(a-b)<.0001f;}

void softwareLab48(const fs::path& root) {
    fs::path isolated;
    {
        lab::Simulation sim;
        p::Controller<true> ctrl(sim.mailbox(),true);
        check(ctrl.view().seen.local.rate==48000 && fs::is_empty(root),"stock lab's transport unexpectedly changed");
        check(ctrl.folder(ctrl.view()),"explicit fixture folder");
        sim.step();
        auto v=ctrl.view();
        auto c=v.controls;
        c.monitor={true,false,1.f}; c.monitorVoice=true;
        check(ctrl.mix(v,c),"explicit local monitor");
        sim.step();
        sim.prepareTarget();
        v=ctrl.view();
        const auto prior=v.seen.external.transport.epoch;
        check(prior && v.external==p::OutputHealth::readyMuted && !sim.sending(),"opening was a Send");
        c=v.controls; c.stream={true,false,.5f};
        check(ctrl.mix(v,c),"explicit Send in real software lab");
        int maxServo=0;
        for(unsigned i=0;i<2600;++i) { // about 34 simulated seconds, no wall-clock sleeps
            sim.step();
            const auto queue=ctrl.view().seen.external.transport.queue;
            check(queue.overruns==0 && queue.underruns==0,"unexpected long-lab queue failure");
            maxServo=std::max(maxServo,std::abs(queue.correctionPpm));
        }
        v=ctrl.view();
        check(maxServo>0 && maxServo<=250 && v.external==p::OutputHealth::rendering &&
              v.monitor.active && v.stream.active,"long software lab never exercised independent clocks");

        check(ctrl.record(v,rawOnly),"start a take during drift");
        sim.step();
        const auto pre=ctrl.view().seen.take.frames;
        check(pre>0 && !ctrl.record(ctrl.view(),rawOnly),"overlapping request replaced the active take");
        sim.injectClockJump();
        sim.step();
        v=ctrl.view();
        check(v.external==p::OutputHealth::badClock && !v.stream.active &&
              v.monitor.active && v.raw==p::RawState::pinned && v.seen.take.frames>pre,
              "secondary clock failure changed lab recording or monitoring");
        sim.prepareTarget();
        v=ctrl.view();
        check(v.seen.external.transport.epoch!=prior && v.external==p::OutputHealth::readyMuted &&
              !sim.sending(),"lab automatically resumed after clock fault");
        c=v.controls; c.stream={true,false,.75f};
        check(ctrl.mix(v,c),"fresh explicit Send after clock fault");
        for(unsigned i=0;i<4;++i) sim.step();
        check(ctrl.view().external==p::OutputHealth::rendering,"replacement didn't send after explicit action");
        sim.disconnectTarget();
        sim.step();
        v=ctrl.view();
        const auto frames=v.seen.take.frames;
        check(v.external==p::OutputHealth::disconnected && frames>pre && frames%128==0 &&
              ctrl.stop(v) && !ctrl.record(ctrl.view(),rawOnly) && sim.lastVerifiedPath().empty(),
              "target drop corrupted the take or Stop was treated as publication");
        sim.step();
        const auto first=ctrl.view();
        const auto path=sim.lastVerifiedPath();
        isolated=path.parent_path();
        const auto wanted=expectedRaw(48000,frames,[](auto i){return i%128==13?-6291456:-3145728;});
        check(!path.empty() && isolated.parent_path()==root && first.raw==p::RawState::preserved &&
              p::complete(first.seen.take) && first.seen.take.frames==frames &&
              read(path/"raw.wav")==wanted,"stock software owner's persisted raw was resampled or changed");
        check(ctrl.record(first,rawOnly),"back-to-back stock lab take");
        sim.step();
        check(ctrl.stop(ctrl.view()),"stop second lab take");
        sim.step();
        const auto second=ctrl.view();
        const auto laterPath=sim.lastVerifiedPath();
        check(p::complete(second.seen.take) && second.seen.take.request!=first.seen.take.request &&
              second.seen.take.source==first.seen.take.source && laterPath!=path &&
              read(laterPath/"raw.wav")==expectedRaw(48000,second.seen.take.frames,
                                                       [](auto i){return i%128==13?-6291456:-3145728;}) &&
              read(path/"raw.wav")==wanted,"later lab take changed raw or modified the first committed file");
    }
    check(!isolated.empty() && !fs::exists(isolated) && fs::is_empty(root),"stock lab cleanup escaped isolation");
}

// Additional packet/rate boundary cases use the exact TakeGraph + independent
// output + Sink used by the software lab. Only callback scheduling and the
// deterministic source samples are supplied by this fixture.
struct Matrix {
    rt::TakeGraph local;
    x::Sink sink;
    rt::IndependentOutput graph{local,sink};
    rt::DualControls controls{{true,false,1.f},{},true};
    rt::ExternalSubscription active{};
    x::OpenFacts opened{};
    rack::Id lease{};
    unsigned rate{}, capture{}, render{};
    std::uint64_t sourceFrame{},targetFrame{}, srcDue{},outDue{};
    std::array<float,256> raw{},voice{},left{},right{},outL{},outR{};
    unsigned heard{};
    int maxServo{};

    void connect(rack::Id id,unsigned sampleRate,unsigned inputPeriod,unsigned outputPeriod) {
        lease=id; rate=sampleRate; capture=inputPeriod; render=outputPeriod;
        sourceFrame=(1ull<<39)+id*4096; targetFrame=(1ull<<42)+id*4096;
        check(local.connectQuiescent({id,rate,capture,rack::Clock::commonCallback,true,{true,false},{true,false}}),
              "local format could not bind precisely");
        voice.fill(.25f);
    }
    [[nodiscard]] x::OpenFacts facts(unsigned outputRate,unsigned outputPeriod,rack::Id incarnation) const {
        return {{{lease,topology,rate,capture},
                 {x::Platform::mac,{0x56,0x47,0x30},incarnation,incarnation,outputRate,outputPeriod},
                 true,true,true,true,true,true},200+incarnation,true,true,true,true};
    }
    [[nodiscard]] x::Request demand(const x::OpenFacts& f) const {
        return {f.seen.source,f.seen.target,{4*render,2048,250}};
    }
    void rejectFormat(unsigned desiredRate,unsigned period,rack::Id incarnation) {
        const auto f=facts(desiredRate,period,incarnation);
        const auto challenge=sink.review(demand(f),f.seen,{});
        check(!challenge.challenge && !sink.confirmOpen(challenge,true,f.seen,{}) &&
              sink.view().phase==x::Phase::idle && graph.maySubmitLocal(lease),
              "unsupported external format was silently coerced");
    }
    void rejectChangedOpen(unsigned badRate,rack::Id generation) {
        const auto exact=facts(rate,render,generation);
        const auto approved=sink.review(demand(exact),exact.seen,{});
        const auto id=sink.confirmOpen(approved,true,exact.seen,{});
        check(id!=0,"the exact nominal plan could not be reserved");
        auto changed=exact;
        changed.seen.target.rate=badRate;
        check(!sink.openedQuiescent(id,changed) && !sink.enable(id,true,changed) &&
              sink.view().reason==x::Fault::unverifiedOpen && graph.maySubmitLocal(lease),
              "post-open format change revived the old authorization");
        const x::CloseProof ack{id,exact.nativeHandle,exact.seen.target,
                                x::fifo::CloseAck::closedAndDrained,false,true,true};
        check(sink.closeQuiescent(ack),"mismatched native attempt lacked exact positive teardown");
    }
    void open(rack::Id generation) {
        opened=facts(rate,render,generation);
        const auto r=sink.review(demand(opened),opened.seen,{});
        const auto id=sink.confirmOpen(r,true,opened.seen,{});
        check(id && sink.openedQuiescent(id,opened) && sink.view().phase==x::Phase::readyMuted,
              "valid equal-nominal route not ready muted");
        active={lease,id,topology};
    }
    void enable() {
        check(sink.enable(active.sinkEpoch,true,opened),"secondary Send requires explicit confirmation");
        srcDue=0; outDue=0; heard=0; maxServo=0;
    }
    static int stampSample(std::uint64_t i) noexcept {return int((i*61u)%2048u)-1024;}
    rt::FanoutResult sourceTick() {
        for(unsigned i=0;i<capture;++i) raw[i]=static_cast<float>(stampSample(sourceFrame+i))/8388608.f;
        const rt::GraphBlock data{sourceFrame,capture,
            {std::span(voice).first(capture),{},{},{},{},std::span(raw).first(capture)},{},{}};
        auto r=graph.renderSource({lease,topology,{sourceFrame,true,false},data},
            {{std::span(left).first(capture),std::span(right).first(capture)},{}},controls,active);
        check(r.local.usable() && graph.maySubmitLocal(lease) && approxPeak(left[capture-1],.25f),
              "secondary failure changed local render");
        for(unsigned i=0;i<capture;++i)
            check(raw[i]==static_cast<float>(stampSample(sourceFrame+i))/8388608.f,"fanout altered raw input");
        sourceFrame+=capture;
        if(local.phase()==rt::TakePhase::capturing)
            check(!local.service(),"write published before Stop boundary");
        return r;
    }
    x::Delivery targetTick(rt::ExternalSubscription sub,rack::Id handle) {
        auto l=std::span(outL).first(render),r=std::span(outR).first(render);
        std::ranges::fill(l,.99f); std::ranges::fill(r,.99f);
        const auto result=graph.renderExternal(sub,{sub.sinkEpoch,handle,{targetFrame,true,false},{l,r}});
        targetFrame+=render;
        if(result.use==x::Disposition::audio) {
            check(graph.maySubmitExternal(sub),"audio escaped final external gate");
            ++heard;
            maxServo=std::max(maxServo,std::abs(sink.view().queue.correctionPpm));
        } else {
            auto zero=[](auto lane){return std::ranges::all_of(lane,[](float a){return a==0.f;});};
            check(result.use==x::Disposition::silence && zero(l) && zero(r),"bad queue replayed external data");
        }
        return result;
    }
    void drive(unsigned sourcePackets,int ppm) {
        const auto end=sourceFrame+std::uint64_t(sourcePackets)*capture;
        while(sourceFrame<end) {
            if(srcDue<=outDue) {
                check(sourceTick().external!=x::Feed::sinkFailed,"unexpected producer fault during drift");
                srcDue+=std::uint64_t(capture)*1'000'000u;
            } else {
                const auto res=targetTick(active,opened.nativeHandle);
                check(res.reason==x::Fault::none,"unexpected output fault during drift");
                outDue+=std::uint64_t(render)*static_cast<unsigned>(1'000'000+ppm);
            }
        }
    }
    x::CloseProof closeProof() const {
        return {active.sinkEpoch,opened.nativeHandle,opened.seen.target,
                x::fifo::CloseAck::closedAndDrained,false,true,true};
    }
    void closeExternal() {
        const auto proof=closeProof();
        auto unknown=proof; unknown.sourceTapDetachedAndDrained=false;
        check(!sink.closeQuiescent(unknown) && sink.closeQuiescent(proof),"external close lost exact drain gate");
        active={};
    }
    rt::CompletedTake stop(std::uint64_t first) {
        const auto end=sourceFrame;
        check(local.requestStop(lease) && !local.service(),"Stop prematurely published");
        (void)sourceTick();
        const auto actual=local.service();
        check(actual && actual->writer.status==rec::TakeStatus::published &&
              actual->firstFrame==first && actual->endFrame==end &&
              actual->writer.frames==end-first,"absolute source frame receipt is not exact");
        return *actual;
    }
};

void exactRateMatrix(const fs::path& root) {
    Matrix s;
    s.connect(50,44100,128,256);
    s.rejectFormat(48000,256,1);
    s.rejectFormat(44100,512,2);
    s.rejectChangedOpen(48000,3);
    s.open(4);
    s.enable();
    s.drive(13000,175); // about 38 virtual seconds at 44.1 kHz
    auto q=s.sink.view().queue;
    check(q.overruns==0 && q.underruns==0 && s.heard>6000 && s.maxServo>0 && s.maxServo<=250,
          "44.1k 128→256 model did not soak independently of packet cadence");

    const auto first=s.sourceFrame;
    const auto dir=root/"take-native-44100";
    check(s.local.requestTake(s.lease,dir,rawOnly).result==rt::TakeStart::requested,"capture 44.1k native raw");
    for(unsigned i=0;i<40 && s.sink.view().phase!=x::Phase::needsDrain;++i)
        (void)s.sourceTick(); // deliberately no target callback: real queue overflow
    q=s.sink.view().queue;
    check(q.overruns==1 && s.sink.view().reason==x::Fault::queueOverflow &&
          s.local.phase()==rt::TakePhase::capturing && !fs::exists(dir),
          "real overrun did not isolate the secondary leg");
    const auto previous=s.active;
    const auto previousHandle=s.opened.nativeHandle;
    check(s.targetTick(previous,previousHandle).use==x::Disposition::silence,"overflow replayed past audio");
    s.closeExternal();

    s.open(5);
    check(s.active.sinkEpoch!=previous.sinkEpoch &&
          s.targetTick(previous,previousHandle).use==x::Disposition::silence,
          "stale overflow callback altered replacement");
    s.enable();
    s.drive(32,175);
    check(s.heard>0,"positive new Send did not recover");
    for(unsigned i=0;i<24 && s.sink.view().phase!=x::Phase::needsDrain;++i)
        (void)s.targetTick(s.active,s.opened.nativeHandle); // target alone drains FIFO
    check(s.sink.view().reason==x::Fault::queueUnderflow &&
          s.sink.view().queue.underruns==1 && s.local.phase()==rt::TakePhase::capturing,
          "real underflow closed the local take or wasn't latched");
    s.closeExternal();
    (void)s.sourceTick(); // capture resumes at its own exact next frame
    const auto firstDone=s.stop(first);
    const auto frozen=expectedRaw(44100,firstDone.writer.frames,
                                  [first](auto i){return Matrix::stampSample(first+i);});
    check(read(dir/"raw.wav")==frozen,"44.1k was reordered, resampled, or had dropped raw frames");
    check(s.local.requestTake(s.lease,dir,rawOnly).writer==rec::TakeStatus::destinationExists &&
          read(dir/"raw.wav")==frozen,"duplicate take replaced a published 44.1k file");
    check(s.local.revoke(s.lease) && s.local.closedAndDrained(s.lease),"new local rate needs positive close");

    s.connect(51,48000,256,128);
    s.rejectFormat(44100,128,6);
    s.rejectChangedOpen(44100,7);
    s.open(8);
    s.enable();
    s.drive(7000,-160); // about 37 virtual seconds in the other 256→128 packet shape
    q=s.sink.view().queue;
    check(q.overruns==0 && q.underruns==0 && s.heard>13000 && s.maxServo>0 && s.maxServo<=250,
          "48k 256→128 model did not keep a bounded secondary buffer");
    const auto next=s.sourceFrame;
    const auto newer=root/"take-native-48000";
    check(s.local.requestTake(s.lease,newer,rawOnly).result==rt::TakeStart::requested,
          "capture new 48k source");
    s.drive(12,-160);
    check(s.sink.revoke(s.active.sinkEpoch,x::Fault::targetLost),"remove only external destination");
    check(s.targetTick(s.active,s.opened.nativeHandle).use==x::Disposition::silence,"unplug replayed external audio");
    s.closeExternal();
    (void)s.sourceTick();
    const auto second=s.stop(next);
    check(read(newer/"raw.wav")==expectedRaw(48000,second.writer.frames,
                                             [next](auto i){return Matrix::stampSample(next+i);}) &&
          read(dir/"raw.wav")==frozen,"48k take was resampled or altered the committed 44.1k file");
}
}

int main() try {
    Sandbox root;
    softwareLab48(root.path);
    exactRateMatrix(root.path);
    std::puts("PASS long independent clocks, equal-nominal formats, rate-boundary refusal, PCM24 and committed-take protection");
    return 0;
} catch(const std::exception& e) {
    std::fprintf(stderr,"FAIL: %s\n",e.what());
    return 1;
}
