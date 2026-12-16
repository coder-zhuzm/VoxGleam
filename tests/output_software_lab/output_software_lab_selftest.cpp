#include "apps/output-page-lab/simulation.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <stdexcept>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace lab=voxgleam::output_lab;
namespace p=voxgleam::routing::output_page;
namespace x=voxgleam::routing::external_sink;
namespace rec=voxgleam::recording;
namespace fs=std::filesystem;

namespace {
using Bytes=std::vector<unsigned char>;
constexpr unsigned block=128,rate=48000;
constexpr std::uint64_t origin=(std::uint64_t{1}<<38)+11,source=31;
constexpr unsigned blocks=30, frames=block*blocks;
constexpr rec::Tracks liveTracks{true,false,true,true};
constexpr rec::Tracks offlineTracks{true,true,false,false};

void check(bool truth,const char* message) {
    if(!truth) throw std::runtime_error(message);
}
bool approxPeak(float a,float b) noexcept {return std::abs(a-b)<.0001f;}
bool level(const p::View& v,float expect) noexcept {
    return v.monitor.active && approxPeak(v.monitor.peak,expect);
}
void tick(lab::Simulation& sim,unsigned steps=1) {
    for(unsigned i=0;i<steps;++i) sim.step();
}

// The only environment changes are process-local to this self-test. Create
// our own root under the prior platform temp; then require the production
// fixture's ordinary std::filesystem temp lookup to use that exact root.
// Never scan the user's system temp or try a different storage fallback.
class IsolatedTemp final {
public:
    IsolatedTemp() {
        const auto system=fs::temp_directory_path();
        std::random_device random;
        for(unsigned i=0;i<8;++i) {
            auto next=system/("vg-lab-selftest-"+std::to_string(random())+"-"+std::to_string(random()));
            if(fs::create_directory(next)) {root=std::move(next); break;}
        }
        check(!root.empty(),"could not reserve isolation root");
        try {
#ifdef _WIN32
            for(const auto* key:{L"TMPDIR",L"TMP",L"TEMP",L"TEMPDIR"})
                check(::SetEnvironmentVariableW(key,root.c_str())!=0,"unable to isolate Windows temp");
#else
            for(const auto* key:{"TMPDIR","TMP","TEMP","TEMPDIR"})
                check(::setenv(key,root.c_str(),1)==0,"unable to isolate process temp");
#endif
            check(fs::equivalent(fs::temp_directory_path(),root),"production temp lookup is outside fixture root");
        } catch(...) {
            clean();
            throw;
        }
    }
    ~IsolatedTemp() {clean();}
    IsolatedTemp(const IsolatedTemp&)=delete;
    IsolatedTemp& operator=(const IsolatedTemp&)=delete;
    fs::path root;
private:
    void clean() noexcept {
        if(root.empty()) return;
        std::error_code error;
        fs::remove_all(root,error);
    }
};
fs::path fixtureChild(const fs::path& root) {
    fs::path created;
    for(const auto& item:fs::directory_iterator(root)) {
        if(item.path().filename()=="unrelated.marker") continue;
        check(created.empty() && item.is_directory(),"expected only one isolated fixture directory");
        check(item.path().filename().string().starts_with("voxgleam-output-lab-"),
              "fixture did not follow software-lab temp policy");
        created=item.path();
    }
    check(!created.empty(),"explicit Folder produced no fixture directory");
    return created;
}
Bytes read(const fs::path& path) {
    check(fs::is_regular_file(path),"expected a regular fixture file");
    std::ifstream f(path,std::ios::binary);
    check(bool(f),"unable to read fixture");
    auto result=Bytes{std::istreambuf_iterator<char>(f),std::istreambuf_iterator<char>()};
    check(!f.bad(),"fixture read failed");
    return result;
}
void fourCC(Bytes& out,const char* letters) {
    for(unsigned i=0;i<4;++i) out.push_back(static_cast<unsigned char>(letters[i]));
}
void le(Bytes& out,std::uint32_t value,unsigned width) {
    for(unsigned i=0;i<width;++i) out.push_back(static_cast<unsigned char>((value>>(8*i))&255));
}
enum class Stem { raw,dry,wet,mix };

// Offline oracle. Recreate the WAV layout independently of VoxGleam's WAV
// writer/reader and enumerate signed PCM24 codes, not the DSP output arrays.
Bytes golden(Stem s) {
    const unsigned channels=s==Stem::raw || s==Stem::dry?1u:2u;
    const unsigned stride=channels*3u, data=frames*stride, pad=data&1u;
    Bytes out;
    out.reserve(44+data+pad);
    fourCC(out,"RIFF"); le(out,36u+data+pad,4); fourCC(out,"WAVE");
    fourCC(out,"fmt "); le(out,16,4); le(out,1,2); le(out,channels,2);
    le(out,rate,4); le(out,rate*stride,4); le(out,stride,2); le(out,24,2);
    fourCC(out,"data"); le(out,data,4);
    for(unsigned f=0;f<frames;++f) {
        const unsigned position=f%block;
        std::int32_t left{};
        switch(s) {
            case Stem::raw: left=position==13?-6291456:-3145728; break;
            case Stem::dry: left=position==21?-4194304:-1048576; break;
            case Stem::wet: left=position==21?2097152:524288; break;
            case Stem::mix: left=position==21?5242880:3670016; break;
        }
        le(out,static_cast<std::uint32_t>(left),3);
        if(channels==2) le(out,1048576,3);
    }
    if(pad) out.push_back(0);
    return out;
}

void verifyReceipt(const p::Take& receipt,std::uint64_t firstBlock,rec::Tracks want) {
    const auto first=origin+firstBlock*block;
    check(p::complete(receipt) && receipt.source==source && receipt.originalMono &&
          p::sameTracks(receipt.pinned,want) && receipt.state==p::TakeState::saved &&
          receipt.writer==rec::TakeStatus::published && receipt.first==first &&
          receipt.end==first+frames && receipt.frames==frames,
          "positive Take receipt did not describe the requested source, tracks and exact frame range");
}

void run(const fs::path& root) {
    p::Controller<> passive;
    const auto passiveView=passive.view();
    check(!passiveView.synthetic && !passive.folder(passiveView) &&
          !passive.record(passiveView,liveTracks) && fs::is_empty(root),
          "ordinary startup accepted an intent or touched the fixture directory");

    const Bytes marker{0x6f,0x77,0x6e,0x65,0x72,0x2d,0x6f,0x75,0x74,0x73,0x69,0x64,0x65};
    const auto sibling=root/"unrelated.marker";
    fs::path work,livePath,offlinePath;
    {
        // Construction corresponds to the explicit enter-experiment button.
        // Neither this nor timer ticks alone may allocate the destination.
        lab::Simulation sim;
        p::Controller<true> ctrl(sim.mailbox(),true);
        auto v=ctrl.view();
        check(v.synthetic && v.seen.local.source==source && sim.sourceReady() &&
              !sim.targetReady() && !sim.sending() && !v.seen.local.folderChosen &&
              !v.controls.monitor.enabled && !v.controls.stream.enabled &&
              !ctrl.record(v,liveTracks) && fs::is_empty(root),"enter silently recorded or opened output");
        tick(sim); // 10 primary blocks, still inert
        check(fs::is_empty(root) && sim.lastVerifiedPath().empty() && !ctrl.view().mayRecord,
              "unrequested tick created temp files");
        {
            std::ofstream f(sibling,std::ios::binary);
            f.write(reinterpret_cast<const char*>(marker.data()),static_cast<std::streamsize>(marker.size()));
            f.close();
            check(bool(f),"could not create sibling cleanup sentinel");
        }

        check(ctrl.folder(ctrl.view()) && !ctrl.view().mayRecord,"folder intent changed readiness before owner ran");
        tick(sim); // 20 primary blocks
        work=fixtureChild(root);
        check(fs::is_empty(work) && !sim.locationFailed() && ctrl.view().mayRecord,
              "Folder alone wrote data or failed to establish isolated destination");

        v=ctrl.view();
        auto c=v.controls;
        c.monitor={true,false,1.f}; c.monitorVoice=true;
        check(ctrl.mix(v,c),"explicit local monitor intent");
        tick(sim); // 30 primary blocks
        v=ctrl.view();
        check(level(v,.625f) && !v.controls.stream.enabled && !v.stream.active && !sim.sending(),
              "local monitor automatically enabled external output");

        sim.prepareTarget();
        v=ctrl.view();
        check(sim.targetReady() && !sim.sending() && v.external==p::OutputHealth::readyMuted &&
              v.streamReady && !v.stream.active && !v.controls.stream.enabled,
              "prepare is not permission to Send");
        tick(sim); // 40 primary blocks, still muted at the second target
        v=ctrl.view();
        c=v.controls; c.stream={true,false,.5f};
        check(ctrl.mix(v,c),"explicit separate Send");
        tick(sim); // 5 primary and 5 external callbacks, ready after FIFO prime
        v=ctrl.view();
        check(level(v,.625f) && v.external==p::OutputHealth::rendering &&
              v.stream.active && approxPeak(v.stream.peak,.3125f) &&
              v.controls.monitor.enabled && v.controls.stream.enabled,
              "separate bus gain, pre-monitor tap or priming was not real");

        check(ctrl.record(v,liveTracks) && sim.lastVerifiedPath().empty() && !fs::exists(work/"take-1"),
              "record request published before callback/Stop");
        tick(sim); // source [45,50)
        v=ctrl.view();
        check(v.raw==p::RawState::pinned && v.seen.take.frames==5*block &&
              v.seen.take.state==p::TakeState::recording && v.seen.take.source==source,
              "take receipt did not bind to the prepared source");
        c=v.controls; c.monitorVoice=false;
        check(ctrl.mix(v,c),"explicit ear-return change");
        tick(sim); // source [50,55), external unaffected
        v=ctrl.view();
        check(level(v,.25f) && v.stream.active && approxPeak(v.stream.peak,.3125f) &&
              v.seen.take.frames==10*block && v.raw==p::RawState::pinned,
              "ear-return contaminated the external stream or raw take");

        sim.disconnectTarget();
        v=ctrl.view();
        check(v.external==p::OutputHealth::disconnected && !sim.targetReady() &&
              !sim.sending() && !v.stream.active && v.mayStop &&
              v.raw==p::RawState::pinned && v.seen.take.frames==10*block,
              "disconnect touched the take or let old external samples remain");
        tick(sim,2); // source [55,75), ten primary callbacks per tick
        v=ctrl.view();
        check(level(v,.25f) && v.seen.take.frames==frames &&
              v.seen.take.state==p::TakeState::recording && !fs::exists(work/"take-1") &&
              sim.lastVerifiedPath().empty(), "external disappearance lost primary frames or caused early publish");
        check(ctrl.stop(v) && ctrl.view().seen.take.state==p::TakeState::stopping &&
              !fs::exists(work/"take-1"),"Stop intent falsely reported publication");
        tick(sim); // stop at source index 75, primary continues through 84
        v=ctrl.view();
        verifyReceipt(v.seen.take,45,liveTracks);
        livePath=sim.lastVerifiedPath();
        check(v.raw==p::RawState::preserved && level(v,.25f) && sim.sourceReady() &&
              v.external==p::OutputHealth::disconnected && livePath.parent_path()==work &&
              livePath.filename()=="take-1" && fs::is_directory(livePath),
              "the native audio graph's isolated fixture receipt was stale");
        check(read(livePath/"raw.wav")==golden(Stem::raw) &&
              read(livePath/"wet.wav")==golden(Stem::wet) &&
              read(livePath/"mix.wav")==golden(Stem::mix) &&
              !fs::exists(livePath/"dry.wav"),"PCM24 or selected live stems differ from offline oracle");

        // Same explicit duration, entirely without an external target and
        // with a different selection. Raw bytes must be identical.
        check(ctrl.record(v,offlineTracks),"cannot request offline comparison");
        tick(sim,3); // source [85,115)
        v=ctrl.view();
        check(!v.stream.active && level(v,.25f) && v.seen.take.frames==frames &&
              ctrl.stop(v),"offline take did not match the source duration");
        tick(sim); // stop at source index 115
        v=ctrl.view();
        verifyReceipt(v.seen.take,85,offlineTracks);
        offlinePath=sim.lastVerifiedPath();
        check(offlinePath!=livePath && offlinePath.parent_path()==work && fs::is_directory(offlinePath),
              "offline take reused or overwrote an existing path");
        const auto raw=read(offlinePath/"raw.wav");
        check(raw==golden(Stem::raw) && raw==read(livePath/"raw.wav") &&
              read(offlinePath/"dry.wav")==golden(Stem::dry) &&
              !fs::exists(offlinePath/"wet.wav") && !fs::exists(offlinePath/"mix.wav"),
              "raw changed across real fixture writes or offline tracks were not independent");
        check(read(sibling)==marker,"fixture touched a file outside its directory");
    }
    check(!fs::exists(work) && !fs::exists(livePath) && !fs::exists(offlinePath) &&
          read(sibling)==marker &&
          std::distance(fs::directory_iterator(root),fs::directory_iterator{})==1,
          "fixture teardown did not delete only its own temporary directory");
}
} // namespace

int main() try {
    IsolatedTemp temp;
    run(temp.root);
    std::puts("PASS synthetic output lab: explicit arms, independent clocks/controls, exact 3840-frame PCM24 and fixture-only cleanup");
    return 0;
} catch(const std::exception& e) {
    std::fprintf(stderr,"FAIL: %s\n",e.what());
    return 1;
}
