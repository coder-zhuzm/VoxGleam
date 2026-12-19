#include "core/playback/aligned_player.hpp"
#include "core/playback/sealed_pair_render.hpp"
#include <array>
#include <cmath>
#include <cstdlib>
#include <new>
#include <stdexcept>
#include <iostream>
#include <limits>
#include <optional>
using voxgleam::playback::AlignedPlayer;
using voxgleam::playback::Clip;

void require(bool ok,const char* msg) { if(!ok) throw std::runtime_error(msg); }
namespace {
thread_local bool watchPairAllocation{};
thread_local unsigned pairAllocations{};
void* allocate(std::size_t size) {
    if(watchPairAllocation) ++pairAllocations;
    if(auto* p=std::malloc(size?size:1)) return p;
    throw std::bad_alloc();
}
}
void* operator new(std::size_t size) {return allocate(size);}
void* operator new[](std::size_t size) {return allocate(size);}
void operator delete(void* p) noexcept {std::free(p);}
void operator delete[](void* p) noexcept {std::free(p);}
void operator delete(void* p,std::size_t) noexcept {std::free(p);}
void operator delete[](void* p,std::size_t) noexcept {std::free(p);}

namespace {
using voxgleam::playback::PairBlockStatus;
using voxgleam::playback::PairCursor;
using voxgleam::playback::renderSealedPair;

enum class Voice { raw, printed };
struct PairSource {
    struct Timeline { std::uint64_t frames; unsigned rate; };
    struct Frame { float left,right; };
    bool simulateMissing{};
    constexpr std::optional<Timeline> timeline(unsigned ticket) const noexcept {
        if(ticket!=34) return {};
        return Timeline{8,48000};
    }
    constexpr std::optional<Frame> at(unsigned ticket,Voice lane,std::uint64_t frame) const noexcept {
        if(ticket!=34 || frame>=8 || (simulateMissing && frame==4)) return {};
        const auto v=(float(frame)+1.f)/16.f;
        return lane==Voice::raw?Frame{v,v}:Frame{v,-v}; // Stereo Wet folds to silence in a mono player.
    }
};

void stereoPairBlocks() {
    PairSource pair;
    PairCursor cursor;
    std::array<float,3> left{},right{};
    const auto silent=[&]{return left==std::array<float,3>{} && right==left;};
    const auto render=[&](Voice lane,bool play,unsigned rate=48000,unsigned ticket=34,
                          std::optional<std::uint64_t> seek={}) {
        left.fill(9.f);
        right.fill(-9.f);
        watchPairAllocation=true;
        const auto result=renderSealedPair(pair,ticket,lane,{play,seek},rate,cursor,left,right);
        watchPairAllocation=false;
        return result;
    };
    auto block=render(Voice::printed,false);
    require(block.status==PairBlockStatus::paused && block.canSubmit() && silent() &&
            !block.renderedFrames && cursor.nextFrame==0,"preselected Wet does not autoplay");
    block=render(Voice::raw,true);
    require(block.status==PairBlockStatus::rendered && block.renderedFrames==3 && cursor.nextFrame==3 &&
            left==std::array<float,3>{1.f/16,2.f/16,3.f/16} && right==left,"exact dual-mono RAW");
    block=render(Voice::printed,true);
    require(block.status==PairBlockStatus::rendered && block.renderedFrames==3 && cursor.nextFrame==6 &&
            left==std::array<float,3>{4.f/16,5.f/16,6.f/16} &&
            right==std::array<float,3>{-4.f/16,-5.f/16,-6.f/16},"Wet retains stereo and the same cursor");
    require(render(Voice::raw,false).status==PairBlockStatus::paused && cursor.nextFrame==6 && silent(),
            "paused lane switch does not advance");
    block=render(Voice::printed,true);
    require(block.status==PairBlockStatus::endOfTake && block.renderedFrames==2 && cursor.nextFrame==8 &&
            left==std::array<float,3>{7.f/16,8.f/16,0.f} &&
            right==std::array<float,3>{-7.f/16,-8.f/16,0.f},"end tail cleared on both lanes");
    require(render(Voice::raw,true).status==PairBlockStatus::endOfTake && silent() && cursor.nextFrame==8,
            "never loop or restart at EOF");
    require(render(Voice::raw,true,48000,33).status==PairBlockStatus::unavailable && silent() &&
            cursor.nextFrame==8,"reject stale ticket without emitting sound");
    require(render(Voice::raw,true,44100).status==PairBlockStatus::rateMismatch && silent() &&
            cursor.nextFrame==8,"never resample or use a mismatched device rate");
    require(render(Voice::raw,true,48000,34,9).status==PairBlockStatus::invalidCursor && silent() &&
            cursor.nextFrame==8,"out-of-bounds seek leaves position unchanged");
    require(render(Voice::raw,false,48000,33,3).status==PairBlockStatus::unavailable && silent() &&
            cursor.nextFrame==8,"a stale ticket cannot apply a seek");
    require(render(Voice::printed,false,48000,34,3).status==PairBlockStatus::paused && silent() &&
            cursor.nextFrame==3,"explicit paused seek changes position without play");
    pair.simulateMissing=true;
    require(render(Voice::printed,true,48000,34,2).status==PairBlockStatus::unavailable && silent() &&
            cursor.nextFrame==3,"reject all output and do not apply seek if one frame is unavailable");
    std::array<float,4> overlap{1,2,3,4};
    auto two=std::span(overlap);
    const auto bad=renderSealedPair(pair,34u,Voice::printed,{true,1u},48000u,cursor,two.first(3),two.last(3));
    require(!bad.canSubmit() && bad.status==PairBlockStatus::invalidOutput &&
            overlap==std::array<float,4>{} && cursor.nextFrame==3,"clear and drop overlapping native output");
    left.fill(9.f);
    const auto mono=renderSealedPair(pair,34u,Voice::printed,{true,1u},48000u,cursor,left,{});
    require(!mono.canSubmit() && silent() && cursor.nextFrame==3,"clear and drop mono output; no fold-down");
    require(pairAllocations==0,"synchronous sealed pair callback does not allocate");
}
}

int main() {
 constexpr std::size_t n=2000;
 std::array<float,n> a{}, b{}, c{}, l{},r{};
 for(std::size_t i=0;i<n;++i) {
   const float x=static_cast<float>(i)/float(n)*.5f;
   a[i]=b[i]=x; c[i]=-x;
 }
 Clip tracks[]={{a.data(),n},{b.data(),n},{c.data(),n}};
 AlignedPlayer p; float* out[]={l.data(),r.data()};
 require(p.prepare(tracks,3,48000),"prepare");
 require(!p.select(3)&&!p.seek(n+1),"bounds");
 p.render(out,2,10);
 require(p.position()==0 && l[5]==0,"initially silent");
 p.setPlaying(true); p.render(out,2,300);
 require(p.position()==300 && l[198]==a[198] && l==r,"aligned mono duplication");
 require(p.select(1),"select same waveform");
 p.render(out,2,500);
 for(std::size_t i=0;i<500;++i) require(std::abs(l[i]-a[300+i])<1e-6,"same waveform switch discontinuity");
 p.setLooping(true); require(p.seek(n-20),"near end seek");
 p.render(out,2,60);
 require(p.position()==40 && l[18]==a[n-2] && l[20]==a[0] && l[59]==a[39],"shared loop position");
 require(p.select(2),"select new lane"); p.render(out,2,37);
 require(l[0]>0&& std::abs(l[36])<=std::abs(a[76])+1e-6,"fade starts smoothly");
 require(p.select(0),"interrupt fade"); p.render(out,2,500);
 require(std::abs(l[499]-a[576])<1e-6,"rapid reselect settles at correct frame");
 p.setPlaying(false); p.render(out,2,20);
 require(p.position()==577 && l[0]==0,"pause preserves location");
 p.setLooping(false); require(p.seek(n-3),"seek eof");
 p.setPlaying(true); p.render(out,2,8);
 require(l[2]==a[n-1]&&l[3]==0&&p.position()==n&&!p.isPlaying(),"EOF stop");
 p.setPlaying(true); p.render(out,2,7);
 require(p.position()==7&&l[5]==a[5],"restart after EOF");
 p.setGain(0); p.setLooping(true); p.render(out,2,1500);
 require(std::abs(l[1499])<1e-6,"volume reaches zero");
 Clip invalid[]={{a.data(),n},{b.data(),n-1}};
 require(!p.prepare(invalid,2,48000),"mismatched frame count");
 a[0]=std::numeric_limits<float>::quiet_NaN();
 require(p.prepare(tracks,3,44100),"reprepare");
 p.setPlaying(true); p.render(out,2,1);
 require(l[0]==0&&r[0]==0,"invalid sample stays silent");
 stereoPairBlocks();
 std::cout<<"PASS: mono audition and sealed pair stereo physical RAW/Wet, explicit play, invalid output and lineage\n";
 std::cout<<"PASS: exact shared cursor, identical-lane fade, interrupt, loop/seek, EOF, mute, bounds and nonfinite protection\n";
}
