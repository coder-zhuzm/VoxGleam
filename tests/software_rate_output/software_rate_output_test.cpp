#include "core/routing/software_rate_output.hpp"
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

namespace rt=voxgleam::routing;
namespace rate=rt::software_rate;
namespace x=rt::external_sink;
namespace rec=voxgleam::recording;
namespace rack=voxgleam::rack;
namespace fs=std::filesystem;
namespace {
using Bytes=std::vector<unsigned char>;
constexpr rec::Tracks full{true,true,true,true};
constexpr std::uint64_t srcOrigin=(1ull<<36)+37,convertedOrigin=(1ull<<37)+823,
                        dstOrigin=(1ull<<39)+121;
constexpr rack::Id primary=55,topology=61;
constexpr std::int32_t unit=1<<20;
void expect(bool value,const char* message) {if(!value) throw std::runtime_error(message);}
bool approximatelySame(float x,float y) noexcept {return std::abs(x-y)<.00002f;}
bool zero(std::span<const float> x) noexcept {
    return std::ranges::all_of(x,[](float v){return v==0.f;});
}

struct Playground {
    fs::path path;
    Playground() {
        std::random_device random;
        for(unsigned i=0;i<5 && path.empty();++i) {
            auto p=fs::temp_directory_path()/("vg-rational-fanout-"+std::to_string(random())+
                                                      "-"+std::to_string(random()));
            if(fs::create_directory(p)) path=std::move(p);
        }
        expect(!path.empty(),"reserve fresh fixture-only output directory");
    }
    ~Playground() {std::error_code ec; if(!path.empty()) fs::remove_all(path,ec);}
    Playground(const Playground&)=delete;
    Playground& operator=(const Playground&)=delete;
};
Bytes read(const fs::path& path) {
    std::ifstream f(path,std::ios::binary);
    expect(bool(f),"unable to open published stem");
    Bytes data{std::istreambuf_iterator<char>(f),std::istreambuf_iterator<char>()};
    expect(!f.bad(),"unexpected failure reading published stem");
    return data;
}
void le(Bytes& b,std::uint32_t val,unsigned size) {
    for(unsigned i=0;i<size;++i) b.push_back(static_cast<unsigned char>(val>>(8*i)));
}
void tag(Bytes& b,const char* name) {
    for(unsigned i=0;i<4;++i) b.push_back(static_cast<unsigned char>(name[i]));
}
enum class Tap { raw,dry,wetL,wetR,mixL,mixR };
constexpr std::int32_t pcm(Tap tap,std::uint64_t block,unsigned frame) {
    switch(tap) {
      case Tap::raw: return frame==17?-6*unit:frame==30?3*unit:
                                ((17*block+38*frame)%131<29?-3*unit:-2*unit);
      case Tap::dry: return frame==22?-4*unit:-unit;
      case Tap::wetL: return unit/2;
      case Tap::wetR: return unit;
      case Tap::mixL: return frame==26?6*unit:5*unit;
      case Tap::mixR: return -5*unit;
    }
    return 0;
}
constexpr float inputSample(Tap t,std::uint64_t b,unsigned f) {
    return float(pcm(t,b,f))/float(8*unit);
}
Bytes expectedWav(unsigned hz,unsigned n,std::uint64_t first,unsigned blocks,Tap a,Tap b) {
    const unsigned channels=a==b?1:2, data=blocks*n*3*channels;
    Bytes want;
    tag(want,"RIFF"); le(want,36+data+(data%2),4); tag(want,"WAVE");
    tag(want,"fmt "); le(want,16,4); le(want,1,2); le(want,channels,2);
    le(want,hz,4); le(want,hz*3*channels,4); le(want,3*channels,2); le(want,24,2);
    tag(want,"data"); le(want,data,4);
    for(unsigned block=0;block<blocks;++block)
        for(unsigned sample=0;sample<n;++sample) {
            le(want,static_cast<unsigned>(pcm(a,first+block,sample)),3);
            if(a!=b) le(want,static_cast<unsigned>(pcm(b,first+block,sample)),3);
        }
    if(data%2) want.push_back(0);
    return want;
}
void verify(const fs::path& path,unsigned hz,unsigned frames,std::uint64_t first,unsigned blocks) {
    expect(read(path/"raw.wav")==expectedWav(hz,frames,first,blocks,Tap::raw,Tap::raw),
           "raw byte mismatch: source WAV format/samples/length changed");
    expect(read(path/"dry.wav")==expectedWav(hz,frames,first,blocks,Tap::dry,Tap::dry),"dry changed");
    expect(read(path/"wet.wav")==expectedWav(hz,frames,first,blocks,Tap::wetL,Tap::wetR),"wet changed");
    expect(read(path/"mix.wav")==expectedWav(hz,frames,first,blocks,Tap::mixL,Tap::mixR),"mix changed");
}

struct Rig {
    const unsigned sourceRate,targetRate,n,m;
    const std::uint64_t sourceStep,targetStep;
    rt::TakeGraph take;
    rate::OutputAdapter branch{take};
    rt::DualControls local{};
    rt::ExternalSubscription ticket{};
    x::OpenFacts observed{};
    std::array<float,256> raw{},dry{},voice{},backL{},backR{},wetL{},wetR{},mixL{},mixR{},
                          earL{},earR{},outL{},outR{};
    rack::Id sourceEpoch=primary;
    std::uint64_t block{},targetBlock{},sDue{},tDue{};
    unsigned played{},uiClock{};
    int correction{};

    Rig(unsigned s,unsigned t,unsigned srcFrames,unsigned tgtFrames)
        : sourceRate(s),targetRate(t),n(srcFrames),m(tgtFrames),
          sourceStep(std::uint64_t(n)*targetRate*1'000'000),targetStep(std::uint64_t(m)*sourceRate*1'000'180) {
        expect(bind(),"bind synthetic source only");
        voice.fill(.25f); backL.fill(.125f); backR.fill(-.125f);
    }
    bool bind() noexcept {
        return take.connectQuiescent({sourceEpoch,sourceRate,n,rack::Clock::commonCallback,true,
                                       {true,false},{true,false}});
    }
    std::uint64_t nextSource() const noexcept {return srcOrigin+block*n;}
    x::OpenFacts facts(rack::Id incarnation) const {
        return {{{sourceEpoch,topology,sourceRate,n},
                  {x::Platform::softwareFixture,{27,110,74},incarnation,incarnation,targetRate,m},
                  true,true,true,true,true,true},incarnation+900,true,true,true,true};
    }
    rate::Intent intent(const x::OpenFacts& fresh,unsigned delay=0) const {
        return {{fresh.seen.source,fresh.seen.target,{768,2048,230}},
                 nextSource()+std::uint64_t(delay)*n,convertedOrigin+fresh.nativeHandle*37};
    }
    static x::Time now(unsigned i) noexcept {return x::Time{}+std::chrono::seconds(i);}
    void open(unsigned inc,unsigned originDelay=0,unsigned originSkew=0) {
        observed=facts(inc);
        auto plan=intent(observed,originDelay);
        plan.firstSource+=originSkew;
        const auto a=branch.review(plan,observed.seen,now(++uiClock));
        expect(a.challenge.challenge!=0,"synthetic exact-rate-review rejected");
        ticket=branch.confirm(a,true,observed.seen,now(uiClock));
        expect(bool(ticket)&&branch.openedQuiescent(ticket,observed),"synthetic stereo fixture exact open");
        expect(branch.view().sink.phase==x::Phase::readyMuted && !branch.maySubmit(ticket),
               "opening implicitly started streaming");
        targetBlock=0; sDue=tDue=0; played=0; correction=0;
    }
    void send() {
        expect(!branch.enable(ticket,false,observed) && !branch.maySubmit(ticket) &&
               branch.setGain(ticket,.5f) && branch.enable(ticket,true,observed),
               "explicit separate Send required");
        expect(target(ticket,observed.nativeHandle,true).reason==x::Fault::none &&
               branch.view().sink.phase==x::Phase::priming,"Send bypassed FIFO priming");
        sDue=tDue=0;
    }
    x::CloseProof proof() const noexcept {
        return {ticket.sinkEpoch,observed.nativeHandle,observed.seen.target,
                x::fifo::CloseAck::closedAndDrained,false,true,true};
    }
    void close() {
        auto bad=proof();
        bad.sourceTapDetachedAndDrained=false;
        expect(!branch.closeQuiescent(bad),"closed target before source subscription drained");
        bad=proof(); ++bad.nativeHandle;
        expect(!branch.closeQuiescent(bad),"wrong handle retired target");
        expect(branch.closeQuiescent(proof()),"exact positive synthetic target close rejected");
        ticket={};
    }
    rt::FanoutResult source(bool subscribed=true,bool stampGap=false,rack::Id id=0,bool wrongNominal=false) {
        const auto b=block, at=nextSource()+unsigned(stampGap);
        for(unsigned i=0;i<n;++i) {
            raw[i]=inputSample(Tap::raw,b,i); dry[i]=inputSample(Tap::dry,b,i);
            wetL[i]=inputSample(Tap::wetL,b,i); wetR[i]=inputSample(Tap::wetR,b,i);
            mixL[i]=inputSample(Tap::mixL,b,i); mixR[i]=inputSample(Tap::mixR,b,i);
        }
        earL.fill(.99f); earR.fill(.99f);
        const auto ro=[&](const auto& lane){return std::span(lane).first(n);};
        const auto el=std::span(earL).first(n),er=std::span(earR).first(n);
        const rt::GraphBlock g{at,n,{ro(voice),ro(backL),ro(backR),ro(wetL),ro(wetR),ro(raw)},
                               ro(dry),{ro(mixL),ro(mixR)}};
        const auto result=branch.renderSource({{id?id:sourceEpoch,topology,{at,true,false},g},
                                               wrongNominal?targetRate:sourceRate},
                                               {{el,er},{}},local,subscribed?ticket:rt::ExternalSubscription{});
        for(unsigned i=0;i<n;++i) expect(raw[i]==inputSample(Tap::raw,b,i),"SRC mutated raw memory");
        if(result.local.usable()) {
            expect(take.canSubmit(sourceEpoch) && !id && !stampGap,"invalid local callback accepted");
            if(!local.monitor.enabled) expect(zero(el)&&zero(er),"local did not start muted");
            else if(!local.monitorVoice)
                expect(approximatelySame(el.back(),.125f) && approximatelySame(er.back(),-.125f),"secondary changed local backing");
            else expect(approximatelySame(el.back(),.4375f) && approximatelySame(er.back(),.25f),"secondary changed local voice");
            ++block;
            if(take.phase()==rt::TakePhase::capturing)
                expect(!take.service(),"partial take was published early");
        } else expect(zero(el)&&zero(er),"failed local callback replayed output");
        return result;
    }
    x::Delivery target(rt::ExternalSubscription t,rack::Id handle,bool silence=false,bool gap=false) {
        outL.fill(.99f); outR.fill(.99f);
        const auto offset=dstOrigin+targetBlock*m+unsigned(gap);
        const auto l=std::span(outL).first(m),r=std::span(outR).first(m);
        const auto got=branch.renderTarget(t,{t.sinkEpoch,handle,{offset,true,false},{l,r}});
        if(t.sinkEpoch==ticket.sinkEpoch) ++targetBlock;
        if(got.use==x::Disposition::audio) {
            expect(!silence && branch.maySubmit(t),"nonzero during mute/stale/Stop");
            ++played;
            const auto safe=[](float v){return std::abs(v)<=rack::Mixer::ceiling;};
            expect(std::ranges::all_of(l,safe) && std::ranges::all_of(r,safe),"external peak exceeded bound");
            if(played>4)
                expect(std::ranges::all_of(l,[](float v){return approximatelySame(v,.21875f);}) &&
                       std::ranges::all_of(r,[](float v){return approximatelySame(v,.125f);}),
                       "converted external voice/FX not independent from local monitor or gain");
            correction=std::max(correction,std::abs(branch.view().sink.queue.correctionPpm));
        } else expect(got.use==x::Disposition::silence && zero(l) && zero(r),"stale target data replayed");
        return got;
    }
    void pump(unsigned nSource) {
        const auto until=block+nSource;
        while(block<until) {
            if(sDue<=tDue) {
                const auto a=source();
                expect(a.local.usable() && a.external!=x::Feed::sinkFailed,"unexpected source/FIFO failure");
                sDue+=sourceStep;
            } else {
                expect(target(ticket,observed.nativeHandle).reason==x::Fault::none,"unexpected sink/FIFO failure");
                tDue+=targetStep;
            }
        }
    }
};

void profile(const fs::path& root,unsigned s,unsigned t,unsigned n,unsigned m) {
    Rig r(s,t,n,m);
    {
        auto real=r.facts(1);
        real.seen.target.platform=x::Platform::windows;
        x::Sink stock;
        expect(!stock.review(r.intent(real).visible,real.seen,Rig::now(0)).challenge,
               "ordinary native mismatched request accidentally admitted");
        expect(!r.branch.review(r.intent(real),real.seen,Rig::now(0)).challenge.challenge,
               "software experiment accidentally accepted a native target");
        auto same=r.facts(1);
        same.seen.target.rate=s;
        expect(!stock.review(r.intent(same).visible,same.seen,Rig::now(0)).challenge,
               "ordinary public Sink admitted a fixture endpoint");
        auto fake=r.facts(1);
        auto review=r.branch.review(r.intent(fake),fake.seen,Rig::now(1));
        auto forged=review;
        ++forged.visible.firstConverted;
        expect(review.challenge.challenge && !r.branch.confirm(forged,true,fake.seen,Rig::now(1)) &&
               !r.branch.confirm(review,true,fake.seen,Rig::now(1)),"altered review became authority");
        review=r.branch.review(r.intent(fake),fake.seen,Rig::now(2));
        expect(!r.branch.confirm(review,true,fake.seen,Rig::now(33)),"expired approval was revived");
        review=r.branch.review(r.intent(fake),fake.seen,Rig::now(3));
        const auto bad=r.branch.confirm(review,true,fake.seen,Rig::now(3));
        fake.preparedPlanarOutput=false;
        expect(bool(bad) && !r.branch.openedQuiescent(bad,fake) &&
               !r.branch.enable(bad,true,fake) && r.branch.view().sink.reason==x::Fault::unverifiedOpen &&
               r.branch.closeQuiescent({bad.sinkEpoch,fake.nativeHandle,fake.seen.target,
                                       x::fifo::CloseAck::closedAndDrained,false,true,true}),
               "failed exact-open facts bypassed trust gate or orphaned handle");
    }
    r.open(2,4);
    const auto before=r.facts(2);
    expect(r.source().local.usable() && r.target(r.ticket,before.nativeHandle,true).reason==x::Fault::none &&
           r.take.phase()==rt::TakePhase::idle && fs::is_empty(root),"opening sent or recorded before approval");
    r.local.monitor={true,false,1.f};
    const auto first=r.block, start=r.nextSource();
    const auto takePath=root/"with-conversion";
    expect(r.take.requestTake(r.sourceEpoch,takePath,full).result==rt::TakeStart::requested,
           "explicit take during software routing");
    r.send();
    r.pump(700);
    const auto a=r.branch.view();
    const auto nativeFrames=(r.block-4)*n;
    const auto polyphase=(std::uint64_t(nativeFrames-32)*t+s-1)/s;
    const auto initialCorrection=r.correction;
    expect(r.played>100 && initialCorrection>0 && initialCorrection<=230 &&
           a.sink.phase==x::Phase::sending && a.sink.queue.overruns==0 && a.sink.queue.underruns==0 &&
           a.conversion.sourceFrames==nativeFrames && a.conversion.convertedFrames==polyphase &&
           a.sink.queue.capturedFrames==polyphase && a.sink.queue.renderedFrames==std::uint64_t(r.played)*m,
           "exact nominal-rational phase and independent drift FIFO count");

    const auto prior=r.ticket;
    expect(r.source(false).local.usable(),"detach one subscription blocked primary");
    expect(r.source().external==x::Feed::sinkFailed && r.take.phase()==rt::TakePhase::capturing &&
           !r.branch.maySubmit(prior) && r.branch.view().sink.reason==x::Fault::badClock &&
           r.branch.view().conversion.state==rt::external_rate::State::badTimeline &&
           r.target(prior,before.nativeHandle,true).reason==x::Fault::badClock,
           "gap in external source subscription leaked data or interrupted recording");
    r.close();

    r.open(3);
    expect(r.ticket.sinkEpoch!=prior.sinkEpoch && !r.branch.revoke(prior.sinkEpoch) &&
           r.target(prior,before.nativeHandle,true).reason==x::Fault::none,
           "late old renderer/event disturbed replacement");
    r.send(); r.pump(20);
    expect(r.played>0 && r.target(r.ticket,r.observed.nativeHandle,true,true).reason==x::Fault::badClock &&
           !r.branch.maySubmit(r.ticket),"independent target-clock gap not fail-closed");
    const auto lost=r.ticket;
    const auto lostProof=r.proof();
    r.close();

    r.open(4);
    expect(!r.branch.closeQuiescent(lostProof) && !r.branch.revoke(lost.sinkEpoch),
           "retired epoch could stop new fixture");
    r.send(); r.pump(22);
    const auto end=r.nextSource();
    expect(r.played>0 && r.take.requestStop(r.sourceEpoch) &&
           !r.take.service() && !fs::exists(takePath),"request Stop acted as completion");
    r.pump(1); // a valid source callback acknowledges the precise interval
    auto detached=r.observed;
    detached.seen.targetAvailable=false;
    expect(!r.branch.revalidate(r.ticket,detached) && r.branch.view().sink.reason==x::Fault::targetLost &&
           r.target(r.ticket,r.observed.nativeHandle,true).reason==x::Fault::targetLost,
           "target disconnect at acknowledged STOP leaked output");
    const auto result=r.take.service();
    expect(result && result->reason==rt::TakePhase::ended && result->writer.status==rec::TakeStatus::published &&
           result->firstFrame==start && result->endFrame==end && result->writer.frames==end-start &&
           r.take.canSubmit(r.sourceEpoch),"external disconnect retroactively invalidated acknowledged Stop");
    const auto nRecorded=unsigned((end-start)/n);
    verify(takePath,s,n,first,nRecorded);
    r.close();

    const auto noStopPath=root/"no-positive-stop";
    expect(r.take.requestTake(r.sourceEpoch,noStopPath,full).result==rt::TakeStart::requested,
           "can start new take after successful receipt");
    r.open(5); r.send(); r.pump(18);
    const auto was=r.branch.view().conversion;
    expect(r.played>0 && r.branch.revoke(r.ticket.sinkEpoch) &&
           r.target(r.ticket,r.observed.nativeHandle,true).reason==x::Fault::userStopped &&
           r.source().local.usable() && r.take.phase()==rt::TakePhase::capturing &&
           r.branch.view().conversion.convertedFrames==was.convertedFrames,
           "explicit external Stop flushed samples or stopped local take");
    r.close();

    r.open(6); r.send(); r.pump(18);
    expect(r.take.requestStop(r.sourceEpoch) && !r.take.service() && !fs::exists(noStopPath),
           "second Stop must wait for real primary boundary");
    expect(r.source(true,true).local.drop==rt::GraphDrop::discontinuity &&
           !r.take.canSubmit(r.sourceEpoch) && !r.branch.maySubmit(r.ticket) &&
           r.target(r.ticket,r.observed.nativeHandle,true).reason==x::Fault::sourceLost,
           "source error before Stop ACK replayed audio or let a fake Stop through");
    const auto failed=r.take.service();
    expect(failed && failed->reason==rt::TakePhase::graphFault &&
           !fs::exists(noStopPath),"unacknowledged take partially published");
    const auto old=r.ticket;
    r.close();
    expect(r.take.closedAndDrained(r.sourceEpoch),"real TakeGraph source close");
    ++r.sourceEpoch;
    expect(r.bind(),"fresh synthetic source epoch");
    r.open(7); r.send(); r.pump(20);
    expect(r.played>0 && r.source(true,false,primary).local.drop==rt::GraphDrop::routeClosed &&
           !r.branch.revoke(old.sinkEpoch) && r.branch.maySubmit(r.ticket) &&
           r.take.canSubmit(r.sourceEpoch),"stale source/target age could cut new route");
    expect(r.branch.revoke(r.ticket.sinkEpoch,x::Fault::targetLost) && !r.branch.maySubmit(r.ticket) &&
           r.target(r.ticket,r.observed.nativeHandle,true).reason==x::Fault::targetLost,
           "event revocation failed final gate");
    r.close();

    r.open(8); r.send(); r.pump(18);
    const auto wrongNominal=r.source(true,false,0,true);
    expect(wrongNominal.local.usable() && wrongNominal.external==x::Feed::sinkFailed &&
           r.target(r.ticket,r.observed.nativeHandle,true).reason==x::Fault::sourceLost,
           "unmatched actual producer rate escaped or changed local audio");
    r.close();
    r.open(9,0,1); r.send();
    const auto midBlock=r.source();
    expect(midBlock.local.usable() && midBlock.external==x::Feed::sinkFailed &&
           r.target(r.ticket,r.observed.nativeHandle,true).reason==x::Fault::badClock,
           "scheduled origin straddled a source block and was silently re-timed");
    r.close();
    expect(r.take.revoke(r.sourceEpoch) && r.take.closedAndDrained(r.sourceEpoch),"synthetic primary teardown");
    verify(takePath,s,n,first,nRecorded);
    std::printf("PASS %u->%u, block %u->%u: %u native frames/stem byte-exact; FIFO %llu converted frames; servo %d ppm\n",
                s,t,n,m,nRecorded*n,static_cast<unsigned long long>(polyphase),initialCorrection);
}
}

int main() try {
    Playground scratch;
    const auto up=scratch.path/"up", down=scratch.path/"down";
    expect(fs::create_directory(up)&&fs::create_directory(down),"fixture rate-pair directories");
    profile(up,44100,48000,256,128);
    profile(down,48000,44100,128,256);
    return 0;
} catch(const std::exception& error) {
    std::fprintf(stderr,"FAIL software rate output: %s\n",error.what());
    return 1;
}
