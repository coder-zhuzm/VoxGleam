// Synthetic exact-output integration only; no OS audio APIs are linked.
#include "core/rack/coreaudio_duplex.hpp"
#include "core/rack/coreaudio_backing_workflow.hpp"
#include <array>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <thread>

namespace {
using namespace voxgleam::rack;
using namespace voxgleam::rack::core_audio;
using namespace std::chrono_literals;
void require(bool good,const char* why) { if (!good) throw std::runtime_error(why); }

struct WaveFixture {
    explicit WaveFixture(const char* leaf="known.wav") {
        namespace fs=std::filesystem;
        const auto clock=std::chrono::steady_clock::now().time_since_epoch().count();
        for (unsigned n=0;n<30 && dir.empty();++n) {
            const auto next=fs::temp_directory_path()/("vg-backing-test-"+std::to_string(clock)+"-"+std::to_string(n));
            if (fs::create_directory(next)) dir=next;
        }
        if (dir.empty()) throw std::runtime_error("no fixture directory");
        wav=dir/leaf;
    }
    ~WaveFixture() {
        std::error_code ignored;
        std::filesystem::remove(wav,ignored);
        std::filesystem::remove(dir,ignored);
    }
    void write(unsigned frames=4096,std::int16_t left=8192,std::int16_t right=-4096) {
        using voxgleam::app::detail::integer;
        const unsigned payload=frames*4;
        std::ofstream out(wav,std::ios::binary);
        out.exceptions(std::ios::failbit|std::ios::badbit);
        out.write("RIFF",4); integer(out,36+payload,4); out.write("WAVEfmt ",8);
        integer(out,16,4); integer(out,1,2); integer(out,2,2); integer(out,44100,4);
        integer(out,44100*4,4); integer(out,4,2); integer(out,16,2);
        out.write("data",4); integer(out,payload,4);
        for (unsigned i=0;i<frames;++i) {
            integer(out,static_cast<std::uint16_t>(left),2);
            integer(out,static_cast<std::uint16_t>(right),2);
        }
        out.close();
    }
    std::filesystem::path dir,wav;
};

class FakeHal final : public DuplexHal {
public:
    Snapshot read(const DuplexCandidate& d) noexcept override {
        if (d!=chosen) return {};
        return {{{InventoryStatus::ok,1,1,1},{chosen}},
                {chosen,PhysicalTransport::physical,
                 {chosen.rate,chosen.frames,1,Layout::planarFloat32,true},
                 {chosen.rate,chosen.frames,2,Layout::planarFloat32,true},true,true,false,true,true}};
    }
    Acquisition watch(std::uint32_t id,std::shared_ptr<CycleReceiver> r) noexcept override {
        if (id!=chosen.objectId || receiver) return Acquisition::rejected;
        receiver=std::move(r); return Acquisition::ok;
    }
    Acquisition start(std::uint32_t id,const CycleReceiver& r) noexcept override {
        if (id!=chosen.objectId || receiver.get()!=&r) return Acquisition::rejected;
        ++starts; return Acquisition::ok;
    }
    CloseReceipt close(std::uint32_t id,const CycleReceiver& r) noexcept override {
        if (id!=chosen.objectId || receiver.get()!=&r) return CloseReceipt::unknown;
        if (closing==CloseReceipt::closedAndDrained) receiver.reset();
        return closing;
    }
    const DuplexCandidate chosen{"fixture-only",31,48000,128};
    CloseReceipt closing{CloseReceipt::closedAndDrained};
    std::shared_ptr<CycleReceiver> receiver;
    unsigned starts{};
};
class TracePort final : public CoreAudioBackingPort {
public:
    explicit TracePort(DuplexMonitor& d):device(d){}
    BackingState backingState() noexcept override { return device.backingState(); }
    bool mountBacking(BackingKey k,PreparedRackBacking& pcm) override {
        ++mounts;
        return device.mountBacking(k,pcm);
    }
    bool controlBacking(BackingKey k,BackingCommand c) noexcept override {
        if(c.action==BackingAction::stop) {
            ++stops;
            if(refuseStop) return false;
        }
        if(c.action==BackingAction::remove) ++removes;
        if(c.action==BackingAction::play) ++plays;
        return device.controlBacking(k,c);
    }
    DuplexMonitor& device;
    unsigned mounts{},stops{},removes{},plays{};
    bool refuseStop{};
};
struct Blocks {
    const std::array<float,128> mic{};
    std::array<float,128> left{},right{};
    double tick{};
    void cycle(CycleReceiver& target) {
        left.fill(8.f); right.fill(8.f);
        const std::array<InputBuffer,1> input{{{mic}}};
        const std::array<OutputBuffer,2> output{{{left},{right}}};
        tick+=128;
        require(target.cycle({31,input,output,tick,tick+256,true})!=Disposition::discard,
            "valid planar callback unexpectedly discarded");
    }
    void silent(CycleReceiver& target) {
        cycle(target);
        require(std::all_of(left.begin(),left.end(),[](auto x){return x==0.f;}) &&
                std::all_of(right.begin(),right.end(),[](auto x){return x==0.f;}),"expected silent output");
    }
    void stereo(CycleReceiver& target,float a=.25f,float b=-.125f) {
        cycle(target);
        require(std::abs(left.back()-a)<.03f && std::abs(right.back()-b)<.02f,
                "expected left/right WAV, not mono or a route substitution");
    }
};
template<class Done,class Tick>
void until(Done done,Tick tick,const char* error) {
    const auto quit=std::chrono::steady_clock::now()+3s;
    for(;;) {
        if(done()) return;
        require(std::chrono::steady_clock::now()<quit,error);
        tick();
        std::this_thread::sleep_for(1ms);
    }
}
}

int main() try {
    using Stage=BackingWorkflow::Preparation;
    WaveFixture file("voice-a.wav"); file.write();
    auto source=std::make_shared<const BackingPreview>(readBackingPreview(file.wav));
    WaveFixture other("voice-b.wav"); other.write(3072,-4096,8192);
    auto replacement=std::make_shared<const BackingPreview>(readBackingPreview(other.wav));
    WaveFixture changed("changed.wav"); changed.write();
    auto staleFile=std::make_shared<const BackingPreview>(readBackingPreview(changed.wav));
    std::ofstream(changed.wav,std::ios::binary|std::ios::trunc)<<"invalid file after preview";
    FakeHal hal;
    DuplexMonitor device(hal);
    TracePort track(device);
    BackingWorkflow media;
    require(!media.prepare(track,source),"no stream: no mount preparation");
    const auto zero=DuplexMonitor::Time{};
    const auto ticket=device.connect(hal.chosen,0,true,Monitoring::reviewedSoftwareOnly,zero);
    require(ticket && hal.starts==1,"synthetic exact route open");
    auto callback=hal.receiver;
    Blocks render;
    render.silent(*callback); render.silent(*callback);
    require(device.service(zero)==StreamState::live && !device.backingState().key,
            "callback proof does not approve monitoring or backing");
    require(!media.prepare(track,source),"no independent output approval: no staging");
    CallbackControls mix; mix.mix.armed=true; mix.mix.mic.mute=true;
    require(device.publish(ticket,mix),"synthetic independent monitoring approval");
    const auto key=device.backingState().key;
    require(key && key.rate==48000 && media.prepare(track,source),"ARMED same-lease WAV staging");
    const auto quit=std::chrono::steady_clock::now()+3s;
    while (std::chrono::steady_clock::now()<quit && !media.view().state.totalFrames && !media.view().failed) {
        media.service(&track);
        render.silent(*callback); // selecting/reading/mounting must never play
        std::this_thread::sleep_for(1ms);
    }
    const auto staged=media.view().state.totalFrames;
    require(staged>4096 && staged<4500 && media.view().mounted==source && !media.view().target &&
            track.mounts==1,
            "44.1 to 48 kHz data path and committed source identity");
    track.mounts=0; // Subsequent counters measure replacement only.
    require(!device.controlBacking({key.generation+1,key.rate},{BackingAction::play}),"stale route key cannot play");
    require(device.controlBacking(key,{BackingAction::play}),"explicit play");
    render.stereo(*callback);
    require(device.controlBacking(key,{BackingAction::seek,64}),"seek accepted");
    render.silent(*callback); // explicit play must follow a seek
    require(device.controlBacking(key,{BackingAction::loop,0,true}),"loop whole WAV");
    require(device.controlBacking(key,{BackingAction::seek,staged-1}),"seek to final frame");
    require(device.controlBacking(key,{BackingAction::play}),"explicit restart");
    render.stereo(*callback);
    require(device.backingState().transport.frame<128,"loop wraps without changing endpoints");
    unsigned filled=0;
    for (;filled<32 && device.controlBacking(key,{BackingAction::play});++filled) {}
    require(filled>0 && filled<32,"stale queue saturation");
    require(device.controlBacking(key,{BackingAction::stop}),"Stop cannot be refused by a full queue");
    render.silent(*callback);
    require(!device.backingState().transport.callbackPlaying &&
            !device.backingState().transport.stopPending,"transport cutoff receipt");
    require(!media.prepare(track,nullptr) && track.stops==0 && track.removes==0,
            "cancelled selection must not dispatch any transport action");

    require(device.controlBacking(key,{BackingAction::play}),"restart original before rejected replacement");
    render.stereo(*callback);
    require(media.prepare(track,staleFile) && track.stops==1 && track.removes==0 &&
            device.backingState().transport.stopPending,"preparation stops but retains original");
    require(!media.prepare(track,replacement),"cannot replace an in-flight preparation");
    render.silent(*callback);
    until([&]{return media.view().failed;},[&]{media.service(&track);render.silent(*callback);},
          "the re-read of an altered WAV should fail");
    require(track.removes==0 && track.mounts==0 && !media.view().loading &&
            media.view().state.totalFrames==staged && media.view().preparation==Stage::rejected &&
            media.view().mounted==source && media.view().target==staleFile,
            "invalid replacement discarded previous WAV or gave it the wrong name");
    require(device.controlBacking(key,{BackingAction::play}),"explicit Play retains original PCM after failure");
    render.stereo(*callback);
    track.refuseStop=true;
    require(!media.prepare(track,replacement),"no replacement when stop is refused");
    media.service(&track);
    require(media.view().failed && media.view().mounted==source && media.view().target==replacement &&
            media.view().state.transport.callbackPlaying,"refusal incorrectly attributed or reported stopped");
    track.refuseStop=false;

    require(media.prepare(track,replacement),"stage cancellable replacement");
    media.cancel(); // a job can finish at any point before or after this
    render.silent(*callback);
    media.service(&track);
    require(track.removes==0 && track.mounts==0 && media.view().state.totalFrames==staged &&
            media.view().mounted==source && !media.view().target,
            "cancelled preparation touched previous WAV");

    until([&]{return media.prepare(track,replacement);},
          [&]{media.service(&track);render.silent(*callback);},"stage valid replacement");
    // No callback receipt here. Keep the old allocation, don't unmount or mount.
    until([&]{return media.view().preparation==Stage::waitingStop;},[&]{media.service(&track);},"await exact stop");
    require(track.removes==0 && track.mounts==0 && device.backingState().totalFrames==staged &&
            media.view().mounted==source && media.view().target==replacement,
            "retired before exact stop receipt");
    render.silent(*callback);
    until([&]{return track.removes==1;},[&]{media.service(&track);},"no replacement retirement");
    require(track.mounts==0 && device.backingState().transport.retiring &&
            media.view().preparation==Stage::retiring && !media.view().mounted && media.view().target==replacement,
            "replacement mounted before exact retirement receipt");
    until([&]{return track.mounts==1;},[&]{render.silent(*callback);media.service(&track);},
          "replacement did not mount after exact retirement");
    require(!media.view().failed && !media.view().loading && !track.plays &&
            media.view().state.totalFrames>3072 && media.view().state.totalFrames<3500 &&
            media.view().mounted==replacement && !media.view().target,
            "replacement final status");
    render.silent(*callback);
    require(device.controlBacking(key,{BackingAction::play}),"explicit Play of newly mounted PCM");
    render.stereo(*callback,-.125f,.25f);

    require(media.prepare(track,source),"stage cancellable replacement before port change");
    TracePort wrongOwner(device);
    media.service(&wrongOwner); // same numeric generation but different port
    render.silent(*callback);
    require(!media.view().loading && !wrongOwner.mounts && !wrongOwner.removes &&
            device.backingState().totalFrames>3072 && !media.view().mounted && !media.view().target,
            "late decode or old display identity crossed port ownership");
    until([&]{return media.prepare(track,source);},
          [&]{media.service(&track);render.silent(*callback);},"stage before synthetic unplug");
    callback->fault(RouteFault::disconnected);
    media.service(&track);
    require(!media.view().loading && !media.view().mounted && !media.view().target && track.mounts==1 && track.removes==1,
            "unplugged decode cannot retire or mount");
    hal.closing=CloseReceipt::failed;
    render.silent(*callback);
    require(!device.backingState().key && !device.controlBacking(key,{BackingAction::play}) &&
            device.service(zero)==StreamState::disconnected,"failed native close stays quarantined");
    require(!device.connect(hal.chosen,0,true,Monitoring::reviewedSoftwareOnly,zero),"no reacquire before drain");
    hal.closing=CloseReceipt::closedAndDrained;
    require(device.service(zero)==StreamState::disconnected && device.state()==StreamState::idle,"positive drain");
    render.silent(*callback); // retained fixture pointer must never resurrect old PCM
    require(hal.starts==1,"no acquisition by replacement workflow");
    const auto fresh=device.connect(hal.chosen,0,true,Monitoring::reviewedSoftwareOnly,zero);
    require(fresh && fresh!=ticket && hal.starts==2,"explicit lease renewal");
    Blocks nextClock;
    nextClock.silent(*hal.receiver); nextClock.silent(*hal.receiver);
    require(device.service(zero)==StreamState::live && device.publish(fresh,mix),"explicit renewable approval");
    const auto newKey=device.backingState().key;
    require(newKey && newKey!=key && !device.controlBacking(key,{BackingAction::play}),"previous key rejected");
    for(unsigned i=0;i<10;++i) {media.service(&track);nextClock.silent(*hal.receiver);}
    require(!media.view().state.totalFrames && track.mounts==1 && hal.starts==2,
            "late decode crossed newly approved generation");
    std::puts("PASS silent verified replacement, failure/cancel preserves prior PCM, exact stop and retire receipts, "
              "spurious stale owner, unplug/reopen; synthetic WAV and callback only");
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr,"%s\n",e.what());
    return 1;
}
