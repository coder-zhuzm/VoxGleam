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
    WaveFixture() {
        namespace fs=std::filesystem;
        const auto clock=std::chrono::steady_clock::now().time_since_epoch().count();
        for (unsigned n=0;n<30 && dir.empty();++n) {
            const auto next=fs::temp_directory_path()/("vg-backing-test-"+std::to_string(clock)+"-"+std::to_string(n));
            if (fs::create_directory(next)) dir=next;
        }
        if (dir.empty()) throw std::runtime_error("no fixture directory");
        wav=dir/"known.wav";
    }
    ~WaveFixture() {
        std::error_code ignored;
        std::filesystem::remove(wav,ignored);
        std::filesystem::remove(dir,ignored);
    }
    void write() {
        using voxgleam::app::detail::integer;
        constexpr unsigned payload=4096*4;
        std::ofstream out(wav,std::ios::binary);
        out.exceptions(std::ios::failbit|std::ios::badbit);
        out.write("RIFF",4); integer(out,36+payload,4); out.write("WAVEfmt ",8);
        integer(out,16,4); integer(out,1,2); integer(out,2,2); integer(out,44100,4);
        integer(out,44100*4,4); integer(out,4,2); integer(out,16,2);
        out.write("data",4); integer(out,payload,4);
        for (unsigned i=0;i<4096;++i) {
            integer(out,8192,2);
            integer(out,static_cast<std::uint16_t>(-4096),2);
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
    void stereo(CycleReceiver& target) {
        cycle(target);
        require(std::abs(left.back()-.25f)<.03f && std::abs(right.back()+.125f)<.02f,
                "expected left/right WAV, not mono or a route substitution");
    }
};
}

int main() try {
    WaveFixture file; file.write();
    auto source=std::make_shared<const BackingPreview>(readBackingPreview(file.wav));
    FakeHal hal;
    DuplexMonitor device(hal);
    BackingWorkflow media;
    require(!media.prepare(device,source),"no stream: no mount preparation");
    const auto zero=DuplexMonitor::Time{};
    const auto ticket=device.connect(hal.chosen,0,true,Monitoring::reviewedSoftwareOnly,zero);
    require(ticket && hal.starts==1,"synthetic exact route open");
    auto callback=hal.receiver;
    Blocks render;
    render.silent(*callback); render.silent(*callback);
    require(device.service(zero)==StreamState::live && !device.backingState().key,
            "callback proof does not approve monitoring or backing");
    require(!media.prepare(device,source),"no independent output approval: no staging");
    CallbackControls mix; mix.mix.armed=true; mix.mix.mic.mute=true;
    require(device.publish(ticket,mix),"synthetic independent monitoring approval");
    const auto key=device.backingState().key;
    require(key && key.rate==48000 && media.prepare(device,source),"ARMED same-lease WAV staging");
    const auto quit=std::chrono::steady_clock::now()+3s;
    while (std::chrono::steady_clock::now()<quit && !media.view().state.totalFrames && !media.view().failed) {
        media.service(&device);
        render.silent(*callback); // selecting/reading/mounting must never play
        std::this_thread::sleep_for(1ms);
    }
    const auto staged=media.view().state.totalFrames;
    require(staged>4096 && staged<4500,"44.1 to 48 kHz data path and complete staging");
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
    require(device.controlBacking(key,{BackingAction::play}),"play before synthetic unplug");
    render.stereo(*callback);
    callback->fault(RouteFault::disconnected);
    hal.closing=CloseReceipt::failed;
    render.silent(*callback);
    require(!device.backingState().key && !device.controlBacking(key,{BackingAction::play}) &&
            device.service(zero)==StreamState::disconnected,"failed native close stays quarantined");
    require(!device.connect(hal.chosen,0,true,Monitoring::reviewedSoftwareOnly,zero),"no reacquire before drain");
    hal.closing=CloseReceipt::closedAndDrained;
    require(device.service(zero)==StreamState::disconnected && device.state()==StreamState::idle,"positive drain");
    render.silent(*callback); // retained fixture pointer must never resurrect old PCM
    require(hal.starts==1,"only the selected path was opened");
    std::puts("synthetic WAV -> existing CoreAudio callback port: PASS; no OS I/O");
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr,"%s\n",e.what());
    return 1;
}
