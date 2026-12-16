#include "core/rack/scene_archive.hpp"
#include <array>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <random>
#include <stdexcept>

namespace {
namespace rack=voxgleam::rack;
namespace sc=rack::scene;
namespace ar=sc::archive;
namespace fs=std::filesystem;
using sc::Activity;
using sc::Error;
using sc::Bytes;

void require(bool pass,const char* message) {
    if (!pass) throw std::runtime_error(message);
}
void ok(sc::Result r,const char* message) { require(bool(r),message); }
template<class F> void rejects(F operation,const char* message) {
    try { operation(); }
    catch (const ar::Invalid&) { return; }
    throw std::runtime_error(message);
}
struct Temp {
    fs::path root=fs::canonical(fs::temp_directory_path())/
        ("vg-scene-test-"+std::to_string(std::random_device{}()));
    Temp() { require(fs::create_directory(root),"isolate test directory"); }
    ~Temp() { std::error_code ignored; fs::remove_all(root,ignored); }
};
sc::PluginKey key(unsigned char uid,unsigned char fingerprint) {
    sc::PluginKey id;
    id.uid[0]=uid;
    id.sha256[31]=fingerprint;
    return id;
}
void idle(sc::Editor& e) {
    e.recording(Activity::idle);
    e.streaming(Activity::idle);
}
void rackAndRecovery() {
    sc::Editor e;
    const auto factory=sc::factory();
    require(e.locked(),"unknown transport must lock");
    e.recording(Activity::idle);
    require(e.locked(),"unknown stream must lock");
    e.streaming(Activity::idle);
    ok(e.replace(factory[1].scene),"pop scene");
    ok(e.saveAs(u8"\u6b4c\u58f0"),"save custom scene");
    require(e.saveAs(u8"\u6b4c\u58f0").error==Error::duplicateName,"duplicate name");
    require(e.saveAs(u8" \t").error==Error::invalid,"invalid name");
    // Raw malformed bytes, independent of the compiler's interpretation of u8 escapes.
    constexpr char8_t overlong[] = {static_cast<char8_t>(0xc0), static_cast<char8_t>(0x80)};
    require(e.saveAs(std::u8string_view(overlong, 2)).error==Error::invalid,"invalid UTF-8");
    sc::Scene full=e.snapshot().current;
    full.slots[0]=sc::Insert{key(1,1),false,{0,1,2,0,255}};
    full.slots[1]=sc::Insert{key(2,2),true,{17,0}};
    full.slots[2]=sc::Insert{key(1,1),false,{9}}; // independent second instance
    full.slots[3]=sc::Insert{key(3,3),false,{}};
    const std::array<sc::Candidate,3> scan{{{key(1,1),true},{key(2,2),true},{key(3,3),true}}};
    const auto original=ar::encode(e.snapshot());
    auto wrong=scan;
    wrong[1].key=key(2,9); // same class, different module
    auto r=e.replace(full,wrong);
    require(r.error==Error::missing && r.slot==1,"even bypassed requires exact build");
    wrong[1].key=key(8,2);
    require(e.replace(full,wrong).error==Error::missing,"same binary, different class");
    wrong=scan; wrong[1].allowed=false;
    require(e.replace(full,wrong).error==Error::blocked,"blocked plugin");
    wrong=scan; wrong[2]=wrong[0];
    require(e.replace(full,wrong).error==Error::ambiguous,"duplicate plugin identity");
    require(ar::encode(e.snapshot())==original,"failed replace changed state");
    ok(e.replace(full,scan),"all four insert slots");
    ok(e.saveAs(u8"Band"),"save full rack");
    auto changed=full;
    require(!changed.move(4,0) && !changed.move(0,4),"slot bounds");
    require(changed.move(0,3) && changed.slots[3]==full.slots[0] &&
            changed.slots[0]==full.slots[1],"reorder retains state/bypass");
    require(changed.move(3,0) && changed.slots==full.slots,"move back");
    changed.slots[0]->bypass=true;
    changed.slots[1].reset();
    changed.slots[2]->state={42};
    ok(e.replace(changed,scan),"commit bypass, removal, state");
    require(e.snapshot().users.back().scene.slots==full.slots,"saved copy aliased");
    ok(e.replace(e.snapshot().users.back().scene,scan),"explicit recall");
    const auto bytes=ar::encode(e.snapshot());
    const auto snapshot=ar::decode(bytes);
    require(snapshot.current.slots==full.slots && snapshot.users.front().name==u8"\u6b4c\u58f0",
            "binary state or label not preserved");
    auto sends=std::make_unique<rack::Sends>();
    rack::Engine engine;
    rack::CallbackControls controls;
    require(e.prepareBuiltins(engine,*sends,controls).error==Error::hostUnavailable,
            "catalog resolution must not be treated as hosting");
    for (auto mode:{1,2,3}) {
        e.recording((mode&1)?Activity::busy:Activity::idle);
        e.streaming((mode&2)?Activity::busy:Activity::idle);
        require(e.replace(changed,scan).error==Error::locked &&
                e.restore(ar::decode(original),scan).error==Error::locked &&
                e.saveAs(u8"live").error==Error::locked && e.erase(u8"Band").error==Error::locked &&
                e.prepareBuiltins(engine,*sends,controls).error==Error::locked &&
                ar::encode(e.snapshot())==bytes,"live mutation");
    }
    e.recording(Activity::idle);
    require(e.locked(),"stream owns independent lock");
    e.streaming(Activity::idle);
    ok(e.erase(u8"Band"),"erase user scene");
    require(e.erase(u8"Band").error==Error::notFound,"unknown name");
    ok(e.replace(factory[3].scene),"switch to dry");
    const auto before=ar::encode(e.snapshot());
    require(e.restore(snapshot).error==Error::missing && ar::encode(e.snapshot())==before,
            "missing plugin during restore must be atomic");
    auto broken=snapshot;
    broken.users.back().scene.extraEq[1].db=10;
    require(e.restore(broken,scan).error==Error::invalid && ar::encode(e.snapshot())==before,
            "invalid final user scene partially restored");
    broken=snapshot;
    broken.users.back().name=broken.users.front().name;
    require(e.restore(broken,scan).error==Error::duplicateName,"duplicate user entries");
    broken=snapshot;
    broken.current=factory[3].scene;
    ok(e.restore(broken),"unselected offline slot snapshots remain recoverable");
    require(e.replace(e.snapshot().users.back().scene).error==Error::missing,
            "offline user scene activated without inventory");
    ok(e.restore(snapshot,scan),"restore after missing plugin resolved");
    require(ar::encode(e.snapshot())==bytes,"backup must round-trip byte for byte");
    auto bad=full;
    bad.slots[0]->state.resize(sc::maxSlotBytes+1);
    require(e.replace(bad,scan).error==Error::tooLarge,"slot state limit");
    bad=full; bad.mainGain=std::numeric_limits<float>::quiet_NaN();
    require(e.replace(bad,scan).error==Error::invalid,"non-finite gain");
    bad=full; bad.sendSettings.delayMs=1;
    require(e.replace(bad,scan).error==Error::invalid,"invalid send");
    bad=full; bad.slots[2]->key.uid.fill(0);
    require(e.replace(bad,scan).error==Error::invalid,"empty identity");
    for (auto& s:full.slots) s->state.resize(sc::maxSlotBytes);
    sc::Editor budget;
    idle(budget);
    ok(budget.replace(full,scan),"up to one MiB per slot");
    ok(budget.saveAs(u8"one"),"aggregate bound inclusive");
    require(budget.saveAs(u8"two").error==Error::tooLarge,"aggregate state bound");
    std::puts("PASS four slots, build identity, independent state, locks, atomic recovery, limits");
}

void fileGuards() {
    Temp tmp;
    sc::Snapshot src;
    src.current=sc::factory()[0].scene;
    src.current.slots[0]=sc::Insert{key(4,7),true,{0,100,255,0}};
    src.current.extraEq[1]={1440,1.2,1};
    src.users.push_back({u8"../label",sc::factory()[1].scene});
    const auto bytes=ar::encode(src);
    ar::backup(tmp.root,"test_01",src);
    bool collision=false;
    try { ar::backup(tmp.root,"test_01",{}); }
    catch (const voxgleam::app::detail::Invalid&) { collision=true; }
    require(collision && ar::encode(ar::readBackup(tmp.root,"test_01"))==bytes,"no overwrite");
    std::stop_source cancel;
    cancel.request_stop();
    bool cancelled=false;
    try { ar::backup(tmp.root,"stop",src,cancel.get_token()); }
    catch (const voxgleam::app::detail::Cancelled&) { cancelled=true; }
    require(cancelled && !fs::exists(ar::folder(tmp.root,"stop")),"cancelled backup visible");
    for (std::string_view k:{"","..","../outside","a/b","a\\b","x:y",".","/abs","name "}) {
        rejects([&]{ar::backup(tmp.root,k,src);},"unsafe write key");
        rejects([&]{ar::readBackup(tmp.root,k);},"unsafe read key");
    }
    rejects([&]{ar::backup(".","relative",src);},"relative root");
#ifndef _WIN32
    const auto alias=ar::folder(tmp.root,"alias");
    fs::create_directory_symlink(ar::folder(tmp.root,"test_01"),alias);
    rejects([&]{ar::readBackup(tmp.root,"alias");},"symlink directory");
    const auto link=ar::folder(tmp.root,"link");
    fs::create_directory(link);
    fs::create_symlink(ar::folder(tmp.root,"test_01")/"bank.vgsc",link/"bank.vgsc");
    rejects([&]{ar::readBackup(tmp.root,"link");},"symlink bank");
#endif
    const auto file=ar::folder(tmp.root,"test_01")/"bank.vgsc";
    fs::resize_file(file,ar::maxBytes+1);
    rejects([&]{ar::readBackup(tmp.root,"test_01");},"oversized file");
    for (std::size_t n=0;n<bytes.size();++n)
        rejects([&]{ar::decode(std::span(bytes).first(n));},"truncated backup");
    auto damaged=bytes;
    damaged[15]^=1;
    rejects([&]{ar::decode(damaged);},"damaged backup");
    // Recompute CRC to ensure malformed payloads also fail semantic validation.
    auto corrupt=[&](Bytes v) {
        v.resize(v.size()-4);
        ar::detail::Writer w;
        w.number(ar::detail::checksum(v));
        v.insert(v.end(),w.out.begin(),w.out.end());
        rejects([&]{ar::decode(v);},"accepted malformed but checksummed backup");
    };
    auto plain=ar::encode({});
    damaged=plain; damaged[4]=2; corrupt(damaged); // future version
    damaged=plain; damaged[12]=2; corrupt(damaged); // invalid bool
    damaged=plain; damaged[damaged.size()-8]=255; corrupt(damaged); // user count
    damaged=plain; damaged.insert(damaged.end()-4,0); corrupt(damaged); // suffix
    sc::Snapshot last;
    last.current.slots.back()=sc::Insert{key(4,1),false,{}};
    damaged=ar::encode(last);
    std::fill(damaged.end()-12,damaged.end()-8,255); // blob length = UINT32_MAX
    corrupt(damaged);
    std::puts("PASS private backup, no-replace, path/size guards, CRC and malformed input");
}

void builtins() {
    auto sends=std::make_unique<rack::Sends>();
    for (const auto& preset:sc::factory()) for (unsigned rate:{44100u,48000u}) {
        sc::Editor edit;
        idle(edit);
        ok(edit.replace(preset.scene),"factory");
        ok(edit.restore(ar::decode(ar::encode(edit.snapshot()))),"reload");
        rack::Engine engine;
        rack::CallbackControls controls;
        controls.mix.armed=true;
        ok(edit.prepareBuiltins(engine,*sends,controls),"stage in stopped D4 graph");
        require(!controls.mix.armed,"scene restored arm state");
        rack::DeviceRoute route{10,20,30,rate,128,0};
        require(engine.select(route),"select test route");
        const auto token=engine.confirm(route,true);
        require(edit.prepareBuiltins(engine,*sends,controls).error==Error::engineBusy,"opening edit");
        require(token && engine.start(token,{route,2,2,true}),"open synthetic graph");
        require(edit.prepareBuiltins(engine,*sends,controls).error==Error::engineBusy,"live edit");
        std::array<float,128> mic,left{},right{},back;
        mic.fill(.05f); back.fill(.1f);
        auto render=[&] {
            return engine.process(token,{mic,back,back},{left,right},controls.mix,controls.sends);
        };
        require(render().status==rack::Status::stopped && left.back()==0,"scene auto-started");
        controls.mix.armed=true; // explicit authorization in the synthetic harness only
        for (int i=0;i<25;++i) require(render().status==rack::Status::ok,"graph failed");
        const float expected=preset.scene.effects.hpfHz==0 ? .05f :
                             (preset.scene.backing.mute ? 0.f : .065f);
        require(std::abs(left.back()-expected)<.002f && std::abs(right.back()-expected)<.002f,
                "factory routing, gain or HPF changed");
        engine.stop();
    }
    std::puts("PASS four factory scenes -> archive -> D4 Engine at 44.1/48 kHz, no auto-arm");
}
}
int main() try {
    rackAndRecovery(); fileGuards(); builtins();
    return 0;
} catch (const std::exception& e) { std::fprintf(stderr,"%s\n",e.what()); return 1; }
