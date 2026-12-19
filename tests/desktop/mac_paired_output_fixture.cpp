// Fake lifecycle and Apple Silicon callback ABI. Never calls HAL to
// enumerate devices or open an AudioUnit. Native entry is linked only.
#include "core/playback/mac_paired_output.hpp"
#include "core/playback/mac_output_lease.hpp"
#include <cstdlib>
#include <iostream>

namespace mp=voxgleam::playback::mac_pair_output;
namespace old=voxgleam::playback::mac_output;
namespace rv=voxgleam::desktop::completed_vocal;
namespace rec=voxgleam::recording;
using mp::Lane;
using mp::PlayResult;
using mp::Selection;

namespace {
unsigned checks{};
void check(bool ok,const char* label) {
    if (!ok) { std::cerr<<"FAIL "<<label<<'\n'; std::exit(1); }
    ++checks;
}
constexpr unsigned rate=48000,length=5;
constexpr rv::Ticket ticket{7,8,9,10};
std::vector<char> makeWav(unsigned channels) {
    const auto header=rec::pcm24::header(rate,channels,length*channels*3);
    std::vector<char> wav(header.begin(),header.end());
    auto put=[&](int code) {
        for (unsigned shift:{0u,8u,16u}) wav.push_back(static_cast<char>((unsigned(code)>>shift)&255u));
    };
    for (int i=1;i<=int(length);++i) {
        if (channels==1) put(1048576*i);
        else { put(524288*i); put(-262144*i); }
    }
    if ((length*channels*3)&1u) wav.push_back(0);
    return wav;
}
std::shared_ptr<const rv::Pair> source() {
    auto a=makeWav(1), b=makeWav(2);
    const auto digest=[](std::span<const char> wav,unsigned ch) {
        rec::recovery::Sha256 sum;
        sum.update(wav.subspan(44,length*ch*3u));
        return sum.digest();
    };
    const rv::Receipt sealed{ticket,rec::raw_input::Drain::closedAndDrained,
        {ticket.lease,rec::raw_input::Phase::sealed,{rec::TakeStatus::published,length,{}},100,100+length,
         rec::raw_input::RecordingKind::rawAndPrintedVocal},rate,digest(a,1),digest(b,2)};
    auto pair=rv::Pair::prepare(ticket,sealed,std::move(a),std::move(b));
    check(bool(pair),"exact typed source");
    return std::make_shared<const rv::Pair>(std::move(*pair));
}
const mp::Endpoint stereo{"stereo-uid",15,"Headphones",{},{2},mp::Transport::builtIn,rate};
const mp::Endpoint mono{"mono-uid",16,"Mono",{},{1},mp::Transport::usb,rate};
const mp::Endpoint rate441{"441-uid",17,"44,100 Hz",{},{2},mp::Transport::usb,44100};
const mp::Endpoint virt{"virt-uid",18,"Virtual",{},{2},mp::Transport::virtualDevice,rate};
const mp::Endpoint agg{"agg-uid",19,"Aggregate",{},{2},mp::Transport::aggregate,rate};
struct Grant final : mp::ExclusiveLease {
    explicit Grant(Selection selection):want(selection) {}
    bool current(const rv::Ticket& t,Selection s) const noexcept override {return on && t==ticket && s==want;}
    Selection want;
    bool on{true};
};
struct Fake {
    inline static mp::Snapshot inventory{true,{stereo,mono,rate441,virt,agg}};
    inline static unsigned scans{},starts{},closes{},actual{};
    inline static mp::CallbackLease::Token cookie{};
    inline static bool failStart{},failClose{},startedSilent{};
    bool live{};
    mp::Snapshot snapshot() noexcept { ++scans; return inventory; }
    bool start(const mp::Endpoint& e,unsigned hz,mp::CallbackLease::Token token) noexcept {
        ++starts; cookie=token; actual=e.object;
        float l=3,r=3; float* out[]{&l,&r};
        startedSilent=!mp::CallbackLease::render(token,out,2,1) && l==0 && r==0;
        live=e.rate==hz;
        return live && !failStart;
    }
    bool running() const noexcept { return live; }
    bool close() noexcept { ++closes; if(failClose) return false; live=false; return true; }
};
struct OldClip {
    const float* at(int) const noexcept {return a.data();}
    std::array<float,4> a{.25f,.25f,.25f,.25f};
    int count=1,length=4,rate=48000;
};
using Owner=mp::OutputOwner<Fake>;
auto render(mp::CallbackLease::Token token=Fake::cookie) {
    std::array<float,4> output{9,9,9,9};
    float* out[]{output.data(),output.data()+2};
    (void)mp::CallbackLease::render(token,out,2,2);
    return output;
}
template<class T> void silent(T output,const char* reason) {
    check(std::ranges::all_of(output,[](float q){return q==0;}),reason);
}
void dropped(mp::CallbackLease::Token key,const char* reason) {
    std::array<float,2> outputs{9,8};
    float* lanes[]{outputs.data(),outputs.data()+1};
    check(mp::CallbackLease::renderDevice(key,lanes,2,1)==old::SubmitBlock::drop &&
          outputs==std::array{9.f,8.f},reason);
}

void ownership() {
    Owner owner;
    const auto pair=source();
    check(Fake::scans==0 && Fake::starts==0 && Fake::closes==0 && owner.refresh(false).empty(),
        "inert initialization and nonexplicit refresh");
    const auto rows=owner.refresh(true);
    check(rows.size()==2 && rows.front().id.object==stereo.object && rows.back().id.object==rate441.object,
        "no mono, virtual, aggregate or default in pair menu");
    const auto pick=rows.front().id;
    auto grant=std::make_shared<Grant>(pick);
    check(!owner.choose(pick,false) && !owner.choose({pick.catalog,0},true) &&
          owner.choose(rows.back().id,true),"explicit valid catalog choice only");
    check(owner.play(rows.back().id,ticket,pair,Lane::rawInput,0,std::make_shared<Grant>(rows.back().id),true)
            ==PlayResult::unavailable,"different nominal rate cannot open");
    check(owner.choose(pick,true) && Fake::starts==0,"device choice alone silent");
    check(owner.play(pick,ticket,pair,Lane::rawInput,0,grant,false)==PlayResult::unavailable &&
          owner.play(pick,ticket,pair,Lane::rawInput,0,{},true)==PlayResult::unavailable &&
          owner.play(pick,{7,8,99,10},pair,Lane::rawInput,0,grant,true)==PlayResult::unavailable &&
          owner.play(pick,ticket,pair,Lane::rawInput,length,grant,true)==PlayResult::unavailable &&
          Fake::starts==0,"no implicit play, invalid grant/ticket/cursor rejected");
    old::Lease legacy;
    const auto clip=std::make_shared<const OldClip>();
    const mp::Snapshot exact{true,{stereo}};
    check(legacy.prepare(stereo,exact,clip)!=0 &&
          owner.play(pick,ticket,pair,Lane::rawInput,0,grant,true)==PlayResult::occupied &&
          Fake::starts==0 && legacy.retire(),"actual legacy slot excludes a pair attempt");
    check(owner.play(pick,ticket,pair,Lane::rawInput,0,grant,true)==PlayResult::playing &&
          Fake::startedSilent && Fake::actual==stereo.object && legacy.prepare(stereo,exact,clip)==0,
          "pair excludes legacy; opened exact endpoint after silent start");
    check(render()==std::array{.125f,.25f,.125f,.25f} && owner.position()==2,"raw is centered");
    check(!owner.chooseLane(ticket,Lane::printedVocal,false) &&
          !owner.chooseLane({7,8,99,10},Lane::printedVocal,true) &&
          owner.chooseLane(ticket,Lane::printedVocal,true),"lane-only control is explicit and exact");
    check(render()==std::array{.1875f,.25f,-.09375f,-.125f} && owner.position()==4,
          "Wet preserves different channels at the same playhead");
    check(render()==std::array{.3125f,0.f,-.15625f,0.f} && owner.open() && !owner.playing(),
          "EOF last frame plus zeros; retains route until stopped");
    check(owner.service(ticket) && !owner.open() && owner.position()==length,"EOF close and final position");
    const auto stale=Fake::cookie;
    check(owner.play(pick,ticket,pair,Lane::printedVocal,1,grant,true)==PlayResult::playing &&
          Fake::cookie!=stale,"explicit replay gets a new token and start position");
    mp::CallbackLease::revoke(stale);
    dropped(stale,"late callback is dropped without touching current buffers");
    check(render()==std::array{.125f,.1875f,-.0625f,-.09375f},"late token cannot revoke current");
    check(owner.stop(),"normal replay close");
}

void faults() {
    Owner owner;
    auto pair=source();
    auto known=owner.refresh(true).front().id;
    auto grant=std::make_shared<Grant>(known);
    check(owner.choose(known,true),"initial route selection");
    auto changed=stereo;
    changed.uid="different physical object under same display name";
    const auto prior=Fake::inventory;
    Fake::inventory={true,{changed}};
    const auto starts=Fake::starts;
    check(owner.play(known,ticket,pair,Lane::printedVocal,0,grant,true)==PlayResult::changed &&
          Fake::starts==starts,"identity changed: no default or display-name fallback");
    Fake::inventory=prior;
    const auto renewed=owner.refresh(true).front().id;
    check(known!=renewed && !owner.choose(known,true) && owner.choose(renewed,true),"stale catalog rejected");
    grant=std::make_shared<Grant>(renewed);
    Fake::failStart=Fake::failClose=true;
    check(owner.play(renewed,ticket,pair,Lane::printedVocal,0,grant,true)==PlayResult::quarantined &&
          owner.open() && !owner.playing(),"partial start is positively quarantined");
    dropped(Fake::cookie,"failed opening callback cannot submit");
    Fake::failStart=Fake::failClose=false;
    check(owner.stop() && !owner.open() &&
            owner.play(renewed,ticket,pair,Lane::rawInput,0,grant,true)==PlayResult::unavailable,
          "failed selection never reopens automatically");

    known=owner.refresh(true).front().id;
    grant=std::make_shared<Grant>(known);
    check(owner.choose(known,true) &&
          owner.play(known,ticket,pair,Lane::printedVocal,0,grant,true)==PlayResult::playing,"new choice");
    const std::weak_ptr<const rv::Pair> pinned=pair;
    const std::weak_ptr<Grant> host=grant;
    grant->on=false; grant.reset(); pair.reset();
    Fake::failClose=true;
    check(!owner.service(ticket) && owner.open() && !owner.playing() &&
          !pinned.expired() && !host.expired(),"revoked grant retains source and transport until drain");
    dropped(Fake::cookie,"late callback in quarantine cannot submit");
    check(owner.refresh(true).empty(),"no replacement route before positive close");
    Fake::failClose=false;
    check(owner.stop() && !owner.open() && pinned.expired() && host.expired(),"positive drain releases both");

    known=owner.refresh(true).front().id;
    check(owner.choose(known,true) && owner.play(known,ticket,source(),Lane::printedVocal,0,
          std::make_shared<Grant>(known),true)==PlayResult::playing,"exact play after recovery");
    std::array<float,2> aliased{9,9};
    float* out[]{aliased.data(),aliased.data()};
    const auto before=owner.position();
    check(mp::CallbackLease::renderDevice(Fake::cookie,out,2,2)==old::SubmitBlock::drop &&
          !owner.playing() && owner.position()==before,"aliased lanes fault with no cursor movement");
    silent(aliased,"active rendering owner clears bounded output it can safely own");
    check(owner.service(ticket) && !owner.open(),"fault detaches route, never restarts");
}

#if defined(__APPLE__)
struct NativeBlock {
    struct List { UInt32 mNumberBuffers; AudioBuffer mBuffers[2]; };
    static_assert(offsetof(List,mBuffers)==offsetof(AudioBufferList,mBuffers));
    std::array<float,2> l{},r{};
    List d{2,{{1,UInt32(sizeof(l)),l.data()},{1,UInt32(sizeof(r)),r.data()}}};
    AudioUnitRenderActionFlags flags{};
    OSStatus emit(mp::CallbackLease::Token key) noexcept {
        return mp::HalDriver::Unit::render(reinterpret_cast<void*>(key),&flags,nullptr,0,2,
                                         reinterpret_cast<AudioBufferList*>(&d));
    }
};
struct AbiDriver : Fake {
    inline static bool nativeStartupSilent{};
    bool start(const mp::Endpoint& e,unsigned r,mp::CallbackLease::Token token) noexcept {
        const auto made=Fake::start(e,r,token);
        NativeBlock b;
        nativeStartupSilent=b.emit(token)==noErr && (b.flags&kAudioUnitRenderAction_OutputIsSilence)
            && b.l[0]==0.f && b.r[0]==0.f;
        return made;
    }
};
void nativeAbi() {
    auto volatile nativeEntry=&mp::HalDriver::start;
    auto volatile oldEntry=&old::Unit::start;
    check(nativeEntry!=nullptr && oldEntry!=nullptr,"link both native output entries without executing");
    mp::NativeOutputOwner idle;
    check(!idle.open() && idle.stop(),"native constructor is inert");
    mp::OutputOwner<AbiDriver> owner;
    const auto pick=owner.refresh(true).front().id;
    check(owner.choose(pick,true) && owner.play(pick,ticket,source(),Lane::printedVocal,0,
          std::make_shared<Grant>(pick),true)==PlayResult::playing &&
          AbiDriver::nativeStartupSilent,"actual AUHAL callback ABI silent before explicit Play");
    NativeBlock b;
    check(b.emit(Fake::cookie)==noErr && !(b.flags&kAudioUnitRenderAction_OutputIsSilence) &&
          b.l[0]==.0625f && b.r[0]==-.03125f,"actual planar ABI preserves Wet stereo channels");
    const auto before=owner.position();
    b.d.mBuffers[1].mData=b.l.data();
    check(b.emit(Fake::cookie)==kAudio_ParamError && !owner.playing() &&
          owner.position()==before && b.l[0]==0 && b.r[0]==-.03125f,
          "AUHAL drops aliased native buffers and clears only callback-owned spans");
    b.d.mBuffers[1].mData=b.r.data();
    check(b.emit(Fake::cookie)==kAudio_ParamError && b.r[0]==-.03125f &&
          (b.flags&kAudioUnitRenderAction_OutputIsSilence) && owner.stop(),
          "stale native callback drops and cannot touch buffers");
    check(owner.play(pick,ticket,source(),Lane::printedVocal,0,std::make_shared<Grant>(pick),true)
          ==PlayResult::playing,"new exact native buffer fixture");
    b.d.mBuffers[1].mDataByteSize=3;
    check(b.emit(Fake::cookie)==kAudio_ParamError && !owner.playing() &&
          owner.position()==0 && owner.stop(),"malformed native byte metadata drops without cursor movement");
}
#endif
}
int main() {
    ownership();
    faults();
#if defined(__APPLE__)
    nativeAbi();
#endif
    std::cout<<"PASS Mac paired output: "<<checks<<" checks; no real endpoint opened\n";
}
