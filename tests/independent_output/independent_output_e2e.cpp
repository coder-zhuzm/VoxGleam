#include "core/routing/independent_output.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <random>
#include <stdexcept>

namespace rack=voxgleam::rack;
namespace rec=voxgleam::recording;
namespace rt=voxgleam::routing;
namespace output=rt::external_sink;
namespace fs=std::filesystem;
namespace {

constexpr unsigned hz=48000, n=128;
constexpr rack::Id primaryLease=103,topology=71;
constexpr std::uint64_t sourceOrigin=(1ull<<38)+11, sinkOrigin=(1ull<<41)+29;
constexpr std::uint64_t sourcePeriod=n*1'000'000ull, sinkPeriod=n*1'000'180ull;
constexpr rec::Tracks tracks{true,true,true,true};
constexpr rt::OpenedGraph localProof{primaryLease,hz,n,rack::Clock::commonCallback,true,{true,false},{true,false}};
constexpr output::Source sourceProof{primaryLease,topology,hz,n};
using Lane=std::array<float,n>;
enum class TrackLane : unsigned { raw,dry,wetL,wetR,mixL,mixR };

void require(bool on,const char* what) {
    if(!on) throw std::runtime_error(what);
}
bool closeTo(float v,float expected) noexcept {return std::abs(v-expected)<.00001f;}
bool zero(const Lane& l) noexcept {
    return std::ranges::all_of(l,[](float f){return f==0.f;});
}
struct Scratch {
    fs::path path=fs::temp_directory_path()/("vg-independent-"+std::to_string(std::random_device{}()));
    Scratch() {require(fs::create_directory(path),"reserve isolated fixture directory");}
    ~Scratch() {std::error_code e; fs::remove_all(path,e);}
};
float expected(TrackLane track,std::uint64_t sourceBlock,unsigned i) noexcept {
    switch(track) {
        case TrackLane::raw: return i==13?-.75f:sourceBlock%2?-.375f:-.3125f;
        case TrackLane::dry: return i==21?-.5f:-.125f;
        case TrackLane::wetL: return i==21?.25f:.0625f;
        case TrackLane::wetR: return .125f;
        case TrackLane::mixL: return i==21?.625f:.4375f;
        case TrackLane::mixR: return .125f;
    }
    return 0.f;
}

// Fake observations represent capabilities only for this deterministic
// simulation. No operating-system enumeration, OBS, or device call exists.
output::OpenFacts observation(rack::Id incarnation,rack::Id handle) {
    output::Target t{output::Platform::windows,{1,8,4},incarnation,incarnation,hz,n};
    return {{sourceProof,t,true,true,true,true,true,true},handle,true,true,true,true};
}
struct FakeCallbacks {
    rt::TakeGraph local;
    output::Sink sink;
    rt::IndependentOutput graph{local,sink};
    rt::DualControls controls{};
    rt::ExternalSubscription sub{};
    Lane raw,dry,voice,backL,backR,wetL,wetR,mixL,mixR,earL,earR,externalL,externalR;
    std::uint64_t sourceBlocks{}, sinkBlocks{};
    rack::Id handle{};
    std::uint64_t srcDue{}, outDue{};
    unsigned played{}, primed{};
    int peakCorrectionPpm{};
    bool inspectExternal{};

    FakeCallbacks() {
        voice.fill(.25f); backL.fill(.125f); backR.fill(-.25f);
    }
    [[nodiscard]] std::uint64_t nextSourceFrame() const noexcept {return sourceOrigin+sourceBlocks*n;}
    void sourceTick() {
        const auto a=nextSourceFrame();
        for(unsigned i=0;i<n;++i) {
            raw[i]=expected(TrackLane::raw,sourceBlocks,i);
            dry[i]=expected(TrackLane::dry,sourceBlocks,i);
            wetL[i]=expected(TrackLane::wetL,sourceBlocks,i);
            wetR[i]=expected(TrackLane::wetR,sourceBlocks,i);
            mixL[i]=expected(TrackLane::mixL,sourceBlocks,i);
            mixR[i]=expected(TrackLane::mixR,sourceBlocks,i);
        }
        const rt::GraphBlock b{a,n,{voice,backL,backR,wetL,wetR,raw},dry,{mixL,mixR}};
        const auto x=graph.renderSource({primaryLease,topology,{a,true,false},b},{{earL,earR},{}},
                                        controls,sub);
        require(x.local.usable() && graph.maySubmitLocal(primaryLease),"secondary disrupted source callback");
        require(x.external!=output::Feed::sinkFailed,"unexpected external feed failure");
        if(!controls.monitor.enabled) require(zero(earL)&&zero(earR),"local did not start muted");
        else {
            const float l=controls.monitorVoice?.4375f:.125f;
            const float r=controls.monitorVoice?.125f:-.25f;
            require(closeTo(earL.back(),l) && closeTo(earR.back(),r),"local audio changed with external path");
        }
        for(unsigned i=0;i<n;++i)
            require(raw[i]==expected(TrackLane::raw,sourceBlocks,i),"external bus wrote into raw capture");
        ++sourceBlocks;
        // Actual owner service, not an imitation of disk queue ownership.
        // Tests decide when to consume the final receipt so it isn't lost.
        if(local.phase()==rt::TakePhase::capturing)
            require(!local.service(),"writer published before Stop");
    }
    [[nodiscard]] output::Delivery targetTick(rt::ExternalSubscription selected,rack::Id nativeHandle,
                                               bool requireSilence=false,bool badClock=false) {
        const auto at=sinkOrigin+sinkBlocks*n+(badClock?1:0);
        externalL.fill(.99f); externalR.fill(.99f); // prove no old block escapes
        const auto x=graph.renderExternal(selected,{selected.sinkEpoch,nativeHandle,{at,true,false},
                                                    {externalL,externalR}});
        ++sinkBlocks;
        if(x.use==output::Disposition::audio) {
            require(!requireSilence && graph.maySubmitExternal(selected),"unauthorized external audio");
            ++played;
            const int correction=sink.view().queue.correctionPpm;
            require(std::abs(correction)<=250,"servo exceeded configured bound");
            peakCorrectionPpm=std::max(peakCorrectionPpm,correction);
            if(inspectExternal && played>3) {
                require(std::ranges::count_if(externalL,[](float v){return closeTo(v,.21875f);})>=120 &&
                        std::ranges::all_of(externalR,[](float v){return closeTo(v,.0625f);}),
                        "external-only gain/FX depends on local ear-return");
            }
        } else if(x.use==output::Disposition::silence) {
            ++primed;
            require(zero(externalL)&&zero(externalR),"external path replayed stale buffer");
        } else throw std::runtime_error("valid fake target buffers discarded");
        return x;
    }
    void tick() {
        if(srcDue<=outDue) {
            sourceTick();
            srcDue+=sourcePeriod;
        } else {
            const auto a=targetTick(sub,handle);
            require(a.reason==output::Fault::none,"unexpected external delivery fault");
            outDue+=sinkPeriod;
        }
    }
    void advanceSource(std::uint64_t count) {
        const auto until=sourceBlocks+count;
        while(sourceBlocks<until) tick();
    }
    void enter(const output::OpenFacts& actual,output::Time now) {
        const output::Request request{sourceProof,actual.seen.target,{512,2048,250}};
        const auto review=sink.review(request,actual.seen,now);
        require(review.challenge!=0,"valid consent review");
        const auto id=sink.confirmOpen(review,true,actual.seen,now);
        require(id!=0 && sink.openedQuiescent(id,actual),"fake exact endpoint open");
        sub={primaryLease,id,topology};
        handle=actual.nativeHandle;
        require(sink.view().phase==output::Phase::readyMuted &&
                !graph.maySubmitExternal(sub),"opening enabled output");
    }
    void startExternal(const output::OpenFacts& actual) {
        require(sink.setExternalGain(sub.sinkEpoch,.5f)&&sink.enable(sub.sinkEpoch,true,actual),
                "explicit external Send");
        played=0; primed=0; peakCorrectionPpm=0;
        inspectExternal=true;
        const auto first=targetTick(sub,handle,true);
        require(first.use==output::Disposition::silence && sink.view().phase==output::Phase::priming,
                "priming sent nonzero data");
        // A new clock generation may have arbitrary first positions. Retain
        // local frames and use a fresh scheduling origin for this fake output.
        srcDue=0; outDue=0;
    }
};

void verify(const fs::path& folder,std::uint64_t firstBlock,unsigned blocks) {
    const auto stem=[&](const char* filename,unsigned channels,unsigned channel,TrackLane lane) {
        voxgleam::app::detail::WavSource wav(folder/filename);
        require(wav.info.format==1 && wav.info.bits==24 && wav.info.channels==channels &&
                wav.info.sampleRate==hz && wav.info.totalFrames==blocks*n,"PCM24 WAV receipt mismatch");
        const auto audio=wav.decode({0,blocks*n},{},channel).samples;
        for(unsigned i=0;i<audio.size();++i)
            require(audio[i]==expected(lane,firstBlock+i/n,i%n),"lost, altered or cross-wired original tap");
    };
    stem("raw.wav",1,0,TrackLane::raw);
    stem("dry.wav",1,0,TrackLane::dry);
    stem("wet.wav",2,0,TrackLane::wetL);
    stem("wet.wav",2,1,TrackLane::wetR);
    stem("mix.wav",2,0,TrackLane::mixL);
    stem("mix.wav",2,1,TrackLane::mixR);
}

void all(const fs::path& folder) {
    FakeCallbacks f;
    const output::Time start{};
    const auto actual=observation(3,701);
    require(f.local.connectQuiescent(localProof),"fake local route connect");
    f.enter(actual,start);
    f.sourceTick();
    require(f.targetTick(f.sub,f.handle,true).use==output::Disposition::silence &&
            f.local.phase()==rt::TakePhase::idle && !fs::exists(folder),"opening recorded or sent");

    f.controls.monitor={true,false,1.f};
    f.controls.monitorVoice=true;
    f.sourceTick();
    require(f.targetTick(f.sub,f.handle,true).use==output::Disposition::silence,
            "local monitoring implicitly sent to external");
    f.startExternal(actual);
    f.advanceSource(12000); // ~32 simulated seconds, not a wall-clock sleep
    const auto metrics=f.sink.view();
    require(f.played>11000 && f.primed>1 && metrics.phase==output::Phase::sending &&
            metrics.queue.renderedFrames==std::uint64_t(f.played)*n &&
            metrics.queue.overruns==0 && metrics.queue.underruns==0 &&
            f.peakCorrectionPpm>0,
            "independent fake drift never exercised the bounded FIFO");

    const auto firstBlock=f.sourceBlocks;
    const auto firstFrame=f.nextSourceFrame();
    require(f.local.requestTake(primaryLease,folder,tracks).result==rt::TakeStart::requested,
            "explicit Take");
    f.advanceSource(3);
    f.controls.monitorVoice=false;
    f.advanceSource(3); // real local ears hear backing only; secondary still sees processed voice
    require(f.local.phase()==rt::TakePhase::capturing && !fs::exists(folder),
            "take publication advanced without Stop");
    const auto prior=f.sub;
    auto lost=actual; lost.seen.targetAvailable=false;
    require(!f.sink.revalidate(prior.sinkEpoch,lost) &&
            f.sink.view().reason==output::Fault::targetLost &&
            f.sink.view().topology==output::TopologyLease::held &&
            !f.graph.maySubmitExternal(prior), "external disconnect was not isolated");
    require(f.targetTick(prior,f.handle,true).use==output::Disposition::silence,
            "next external callback did not explicitly clear after disappearance");
    auto proof=output::CloseProof{prior.sinkEpoch,f.handle,actual.seen.target,
                                  output::fifo::CloseAck::closedAndDrained,false,false,true};
    require(!f.sink.closeQuiescent(proof),"take or sink subscription not drained");
    require(f.local.phase()==rt::TakePhase::capturing && f.graph.maySubmitLocal(primaryLease),
            "negative close receipt changed the primary");
    f.sourceTick(); // Still supplied the stale external ticket; local remains valid.
    proof.sourceTapDetachedAndDrained=true; // synchronous test has no pending sink callbacks
    require(f.sink.closeQuiescent(proof) &&
            f.sink.view().topology==output::TopologyLease::stoppedAndDrained,
            "positive sink close");

    // A second independent clock can become invalid even though its target
    // handle is still present. Exercise both failure modes inside one take.
    const auto other=observation(4,702);
    f.enter(other,start+std::chrono::seconds(1));
    require(f.sub.sinkEpoch!=prior.sinkEpoch && !f.sink.enable(prior.sinkEpoch,true,actual) &&
            !f.sink.closeQuiescent(proof),"old confirmation/receipt touched a replacement");
    require(f.targetTick(prior,actual.nativeHandle,true).use==output::Disposition::silence,
            "late old renderer leaked or changed the new route");
    f.startExternal(other);
    f.advanceSource(16);
    require(f.played>0 && f.targetTick(f.sub,f.handle,true,true).reason==output::Fault::badClock &&
            f.sink.view().reason==output::Fault::badClock &&
            !f.graph.maySubmitExternal(f.sub),"second-clock gap was not quarantined");
    f.sourceTick();
    const auto clockClosed=output::CloseProof{f.sub.sinkEpoch,f.handle,other.seen.target,
                                             output::fifo::CloseAck::closedAndDrained,false,true,true};
    require(f.sink.closeQuiescent(clockClosed) && f.local.phase()==rt::TakePhase::capturing,
            "closing the broken clock stopped the same take");
    f.sub={}; // unsubscribe without detaching the recording/native local graph
    f.controls.monitorVoice=true;
    for(unsigned i=0;i<4;++i) f.sourceTick();
    const auto endFrame=f.nextSourceFrame();
    require(f.local.requestStop(primaryLease) && !f.local.service() && !fs::exists(folder),
            "Stop request is not a completed write");
    f.sourceTick(); // exact next source frame closes the half-open interval
    const auto end=f.local.service();
    const unsigned blocks=unsigned((endFrame-firstFrame)/n);
    require(end && end->reason==rt::TakePhase::ended && end->writer.status==rec::TakeStatus::published &&
            end->firstFrame==firstFrame && end->endFrame==endFrame &&
            end->writer.frames==endFrame-firstFrame && blocks==28 &&
            f.graph.maySubmitLocal(primaryLease), "positive Stop changed the local lease or lied about interval");
    verify(folder,firstBlock,blocks);

    // Separately verify a normal Stop of only the external leg.
    const auto third=observation(5,703);
    f.enter(third,start+std::chrono::seconds(2));
    f.startExternal(third);
    f.advanceSource(16);
    require(f.played>0 && f.sink.revoke(f.sub.sinkEpoch,output::Fault::userStopped),"explicit external Stop");
    require(f.targetTick(f.sub,f.handle,true).use==output::Disposition::silence,"Stop reused old audio");
    const auto stopped=output::CloseProof{f.sub.sinkEpoch,f.handle,third.seen.target,
                                           output::fifo::CloseAck::closedAndDrained,false,true,true};
    require(f.sink.closeQuiescent(stopped) && f.sink.view().reason==output::Fault::userStopped &&
            f.graph.maySubmitLocal(primaryLease),"external Stop was not independent");
    f.sub={};
    f.sourceTick();
    verify(folder,firstBlock,blocks);
}
}

int main() try {
    Scratch root;
    all(root.path/"take");
    std::puts("PASS software D6 fanout: independent clocks, explicit Send/Take/Stop, sink-only loss, aligned PCM24");
    return 0;
} catch(const std::exception& e) {
    std::fprintf(stderr,"FAIL: %s\n",e.what());
    return 1;
}
