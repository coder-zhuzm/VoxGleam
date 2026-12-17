#include "core/routing/take_graph.hpp"
#include <cstdio>
#include <iterator>
#include <random>
#include <stdexcept>
#include <thread>

namespace rack = voxgleam::rack;
namespace rec = voxgleam::recording;
namespace fs = std::filesystem;
using namespace voxgleam::routing;

namespace {
void require(bool yes,const char* why) { if (!yes) throw std::runtime_error(why); }
struct Scratch {
    fs::path path = fs::temp_directory_path() / ("vg-take-graph-"+std::to_string(std::random_device{}()));
    Scratch() { require(fs::create_directory(path),"reserve test directory"); }
    ~Scratch() { std::error_code ec; fs::remove_all(path,ec); }
};
constexpr OpenedGraph live{10,48000,256,rack::Clock::commonCallback,true,{true,true},{true,true}};
constexpr DualControls both{{true,false,1.f},{true,false,1.f},true};
constexpr auto base = (1ull<<38)+11;
constexpr rec::Tracks every{true,true,true,true};
struct Fixture {
    using Lane=std::array<float,256>;
    Lane raw, dry, vox, backingL, backingR, wetL, wetR, mixL, mixR, earL, earR, liveL, liveR;
    Fixture() {
        raw.fill(-.375f); dry.fill(-.125f); vox.fill(.25f);
        backingL.fill(.125f); backingR.fill(-.25f);
        wetL.fill(.0625f); wetR.fill(.125f);
        mixL.fill(.4375f); mixR.fill(.125f);
        raw[17]=-.75f; dry[22]=-.5f;
        wetL[22]=.25f; mixL[22]=.625f;
    }
    [[nodiscard]] GraphBlock at(std::uint64_t frame) const noexcept {
        return {frame,256,{vox,backingL,backingR,wetL,wetR,raw},dry,{mixL,mixR}};
    }
    [[nodiscard]] DualOutputs out() noexcept { return {{earL,earR},{liveL,liveR}}; }
    void poison() { for (auto lane : {&earL,&earR,&liveL,&liveR}) lane->fill(.9f); }
    [[nodiscard]] bool silent() const {
        for (auto lane : {&earL,&earR,&liveL,&liveR})
            if (!std::ranges::all_of(*lane,[](float x){return x==0.f;})) return false;
        return true;
    }
};
void verifyFile(const fs::path& p,unsigned c,const Fixture::Lane& expected,unsigned blocks) {
    voxgleam::app::detail::WavSource wav(p);
    require(wav.info.bits==24 && wav.info.sampleRate==48000 && wav.info.totalFrames==blocks*256,
            "published WAV format or extent");
    const auto read = wav.decode({0,blocks*256},{},c).samples;
    for (unsigned i=0;i<read.size();++i)
        require(read[i]==expected[i%256],"PCM24 differs from the actual pre-monitor tap");
}
void admission(const fs::path& folder) {
    TakeGraph g;
    auto unready = live;
    unready.captureReady = false;
    require(!g.connectQuiescent(unready),"unavailable capture admitted");
    unready=live; unready.ready.stream=false;
    require(!g.connectQuiescent(unready),"unprepared stream pair admitted");
    unready=live; unready.clock=rack::Clock::measuredShared;
    require(!g.connectQuiescent(unready),"independent callbacks admitted");
    unready=live; unready.approved={}; unready.ready={};
    require(!g.connectQuiescent(unready),"no output leases admitted");
    require(g.requestTake(live.epoch,folder,every).result==TakeStart::notReady &&
            !fs::exists(folder) && fs::is_empty(folder.parent_path()),"opened a writer without ready transport");
    require(g.connectQuiescent(live),"explicit opened route");
    require(g.requestTake(live.epoch-1,folder,every).result==TakeStart::notReady,
            "stale prepare request");
    require(g.requestTake(live.epoch,folder,every).result==TakeStart::requested &&
            g.requestStop(live.epoch),"cancel before any frames");
    Fixture f;
    const auto r=g.render(live.epoch,f.at(base),f.out(),both);
    require(r.usable() && r.take==TakePhase::ended,"boundary reports stop");
    const auto take=g.service();
    require(take && take->writer.status==rec::TakeStatus::noFrames &&
            fs::is_empty(folder.parent_path()),"empty take must not publish");
}
void interleavedWorkflow(const fs::path& folder) {
    TakeGraph g;
    Fixture f;
    require(g.connectQuiescent(live),"arm workflow");
    const auto run=[&](unsigned block,const DualControls& controls) {
        return g.render(live.epoch,f.at(base+block*256),f.out(),controls);
    };
    require(run(0,{}).usable() && f.silent(),"control and recording disarmed without requests");
    require(g.requestTake(live.epoch,folder,every).result==TakeStart::requested &&
            g.requestTake(live.epoch,folder,every).result==TakeStart::busy &&
            !fs::exists(folder),"explicit start queues, not publishes");
    require(run(1,both).usable() && g.phase()==TakePhase::capturing,"begin on exact block");
    require(!g.service() && !fs::exists(folder),"drain cannot publish");
    auto off=both; off.monitorVoice=false;
    require(run(2,off).usable() && f.earL==f.backingL && f.earR==f.backingR &&
            f.liveL==f.mixL && f.liveR==f.mixR,
            "ear off must keep backing and full on-stream signal");
    off.monitor.mute = true;
    require(run(3,off).usable() && f.earL.back()==0.f && f.liveL.back()==.4375f,
            "monitor bus cannot change stream");
    require(g.requestStop(live.epoch) && g.requestStop(live.epoch) &&
            g.phase()==TakePhase::stopRequested && !g.service() && !fs::exists(folder),
            "pending stop is not yet committed");
    require(run(4,both).usable() && g.phase()==TakePhase::ended,"stop without breaking the live graph");
    require(!g.revoke(live.epoch-1) && g.canSubmit(live.epoch),"old fault altered current lease");
    const auto done=g.service();
    require(done && done->writer.status==rec::TakeStatus::published && done->writer.frames==768 &&
            done->firstFrame==base+256 && done->endFrame==base+1024,"precise callback-clock take range");
    verifyFile(folder/"raw.wav",0,f.raw,3); verifyFile(folder/"dry.wav",0,f.dry,3);
    verifyFile(folder/"wet.wav",0,f.wetL,3); verifyFile(folder/"wet.wav",1,f.wetR,3);
    verifyFile(folder/"mix.wav",0,f.mixL,3); verifyFile(folder/"mix.wav",1,f.mixR,3);
    require(!fs::exists(folder/rec::recovery::checkpointName),"default unexpectedly opted into checkpoints");
    require(run(5,both).usable() && g.phase()==TakePhase::idle && !g.service(),
            "stop/publish cannot open another take implicitly");
}

void checkpointWorkflow(const fs::path& folder) {
    TakeGraph g;
    Fixture f;
    fs::create_directory(folder);
    const auto dest=folder/"take";
    require(g.connectQuiescent(live),"arm checkpoint workflow");
    require(g.requestTake(live.epoch,dest,every,true).result==TakeStart::requested,"explicit recovery");
    auto it=fs::directory_iterator(folder);
    require(it!=fs::directory_iterator{} &&
            it->path().filename().string().starts_with(".voxgleam-take-"),"isolated checkpoint stage");
    const auto stage=it->path();
    ++it;
    require(it==fs::directory_iterator{} && !fs::exists(stage/rec::recovery::checkpointName),
            "fresh stage is not eligible before a checkpoint");
    unsigned blocks=0;
    auto run=[&] {
        require(g.render(live.epoch,f.at(base+blocks*256),f.out(),both).usable(),"stamp checkpoint");
        ++blocks;
    };
    while(blocks<187) {run(); require(!g.service(),"no terminal receipt while recording");}
    const auto path=stage/rec::recovery::checkpointName;
    require(!fs::exists(path),"early checkpoint");
    run(); require(!g.service(),"checkpoint is not completion");
    std::ifstream manifest(path,std::ios::binary);
    const std::string data{std::istreambuf_iterator<char>(manifest),{}};
    manifest.close();
    require(data.find("\nfirst "+std::to_string(base)+"\nframes 48128\n")!=std::string::npos &&
            !fs::exists(dest),"verified high device frame origin, unpublished stage");
    require(g.revoke(live.epoch) && g.closedAndDrained(live.epoch),"opted-in disconnection");
    const auto ended=g.service();
    require(ended && ended->writer.status==rec::TakeStatus::cancelled && fs::is_empty(folder),
            "an orderly fault does not make incomplete output recoverable");
}
void routeFaults(const fs::path& folder) {
    Fixture f;
    enum class Fault { noMoreCallbacks, lateCallback, frameGap, wrongCount, alias };
    for (const auto type:{Fault::noMoreCallbacks,Fault::lateCallback,Fault::frameGap,
                         Fault::wrongCount,Fault::alias}) {
        TakeGraph g;
        require(g.connectQuiescent(live) && g.requestTake(live.epoch,folder,every).result==TakeStart::requested,
                "fault fixture arm");
        require(g.render(live.epoch,f.at(base),f.out(),both).usable(),
                "good frame before fault");
        require(!g.service() && !fs::exists(folder),"safe unreleased stage");
        f.poison();
        if (type==Fault::noMoreCallbacks || type==Fault::lateCallback) {
            require(g.requestStop(live.epoch) && g.revoke(live.epoch) && !g.canSubmit(live.epoch),
                    "fault wins before the stop boundary");
            if (type==Fault::lateCallback) {
                const auto r=g.render(live.epoch,f.at(base+256),f.out(),both);
                require(!r.usable() && r.drop==GraphDrop::routeClosed && f.silent(),
                        "late callback leaked already-poisoned native lanes");
            } else {
                require(!g.service(),"no release until callback quiesces");
                require(!g.closedAndDrained(live.epoch-1),"stale close receipt");
            }
            require(g.closedAndDrained(live.epoch),"verified close ack");
        } else {
            auto b=f.at(base+256); auto out=f.out();
            if (type==Fault::frameGap) ++b.firstFrame;
            if (type==Fault::wrongCount) --b.frames;
            if (type==Fault::alias) out.stream.left=f.mixL;
            const auto r=g.render(live.epoch,b,out,both);
            require(!r.usable() && !g.canSubmit(live.epoch),"native error must drop both lanes");
            if (type==Fault::alias) {
                require(!r.buses.outputValid && f.mixL[22]==.625f && f.earL.back()==.9f,
                        "aliased recording tap is never overwritten");
            } else {
                require(r.drop==GraphDrop::discontinuity && f.silent(),"bad frame must clear safe lanes");
            }
            require(g.closedAndDrained(live.epoch),"detach bad route");
        }
        const auto done=g.service();
        require(done && done->reason==TakePhase::graphFault && done->writer.frames==0 &&
                done->firstFrame==0 && done->endFrame==0 && !fs::exists(folder),
                "route failure cannot publish earlier good frames");
        require(!g.connectQuiescent(live),"do not reuse revoked ticket");
    }
}
void workerFailure(const fs::path& folder) {
    Fixture f;
    for (const bool backpressure:{true,false}) {
        TakeGraph g;
        require(g.connectQuiescent(live) && g.requestTake(live.epoch,folder,every).result==TakeStart::requested,
                "writer fault fixture");
        if (backpressure) {
            // No drain: deterministic overflow of the production writer's bounded queue.
            for (unsigned i=0;i<=rec::StemTake::queueBlocks;++i)
                require(g.render(live.epoch,f.at(base+i*256),f.out(),both).usable(),
                        "recording overflow disrupted valid live audio");
        } else {
            f.raw[0]=std::numeric_limits<float>::quiet_NaN();
            require(g.render(live.epoch,f.at(base),f.out(),both).usable() && !g.service(),
                    "writer detected a bad raw-only sample off RT");
            require(g.render(live.epoch,f.at(base+256),f.out(),both).usable(),
                    "raw-only sample affected stream");
            f.raw[0]=-.375f;
        }
        const auto done=g.service();
        require(done && done->reason==TakePhase::writerFault && !done->writer.frames &&
                done->writer.status==(backpressure ? rec::TakeStatus::queueFull : rec::TakeStatus::nonFinite) &&
                !fs::exists(folder) && g.canSubmit(live.epoch),"worker failure receipt or route independence");
    }
}
void twoThreads(const fs::path& folder) {
    TakeGraph g;
    Fixture f;
    require(g.connectQuiescent(live),"start threaded route");
    std::atomic<unsigned> target{}, completed{};
    std::atomic<bool> usable{true};
    std::jthread audio([&](std::stop_token stop) {
        for (unsigned i=0;!stop.stop_requested();) {
            if (i==target.load()) { std::this_thread::yield(); continue; }
            if (!g.render(live.epoch,f.at(base+i*256),f.out(),both).usable()) usable.store(false);
            completed.store(++i);
        }
    });
    auto blocks=[&](unsigned finish) {
        target.store(finish);
        while (completed.load()<finish) std::this_thread::yield();
        require(usable.load(),"RT failed during serialized worker handoff");
    };
    blocks(1);
    require(g.requestTake(live.epoch,folder,every).result==TakeStart::requested,"cross-thread start");
    blocks(9);
    require(g.requestStop(live.epoch) && !g.service(),"cross-thread stop requested");
    blocks(10);
    const auto take=g.service();
    require(take && take->writer.status==rec::TakeStatus::published &&
            take->firstFrame==base+256 && take->endFrame==base+9*256,
            "two-thread take start and stop boundaries");
    blocks(12);
    audio.request_stop(); audio.join();
    require(g.revoke(live.epoch) && g.closedAndDrained(live.epoch),"threaded route closed");
    verifyFile(folder/"mix.wav",0,f.mixL,8);
}
}

int main() try {
    Scratch root;
    admission(root.path/"blocked");
    routeFaults(root.path/"route-error");
    workerFailure(root.path/"worker-error");
    require(fs::is_empty(root.path),"any failed take left pending or published files");
    interleavedWorkflow(root.path/"graph");
    checkpointWorkflow(root.path/"checkpoint");
    twoThreads(root.path/"threaded");
    std::puts("PASS common-clock callback -> two buses + four PCM24 taps: explicit start/stop, "
              "precise epoch/frame bounds, silent drop, queue/writer/close failure, live routes isolated");
    return 0;
} catch (const std::exception& e) { std::fprintf(stderr,"FAIL: %s\n",e.what()); return 1; }
