// SPDX-License-Identifier: MIT
// No files, audio devices, native frameworks, timing, or GUI.
#include "core/playback/timeline_stereo_packet.hpp"
#include <cstdlib>
#include <cstring>
#include <iostream>

namespace p=voxgleam::playback::timeline_stereo_packet;
using S=p::Status;
namespace {
unsigned checks{};
void require(bool b,const char* why) {
    ++checks;if(!b){std::cerr<<"FAIL stereo selection packet: "<<why<<'\n';std::exit(1);}
}
template<class Lane>bool zero(const Lane& lane) {
    return std::ranges::all_of(lane,[](float x){return x==0.0f;});
}
constexpr std::array<std::array<std::int32_t,2>,7> frames{{
    {-8388608,8388607},{-1,1},{101,-101},{0,0},{-100009,56291},{3,-7},{60001,7860}
}};
std::vector<char> wav(unsigned rate=48000,unsigned channels=2) {
    const auto head=voxgleam::recording::pcm24::header(rate,channels,frames.size()*3*channels);
    std::vector<char> result(head.begin(),head.end());
    for(auto f:frames)for(unsigned channel=0;channel<channels;++channel) {
        const auto sample=static_cast<std::uint32_t>(f[channel]);
        for(unsigned i=0;i<3;++i)result.push_back(static_cast<char>((sample>>(8*i))&255u));
    }
    return result;
}
// Reduced output-only callback shape: no SDK and no actual routing. The
// authoritative cursor is committed only after checking the already granted
// permit immediately before submitting both native-float planes.
struct Callback {
    const p::Selection& packet;
    p::Epoch& permit;
    p::Cursor& authoritative;
    [[nodiscard]] p::Result pull(std::span<float> l,std::span<float> r,bool retireBeforeSubmit=false) {
        auto next=authoritative;
        const auto block=packet.fill(l,r,48000,next);
        if(retireBeforeSubmit)permit.store(0,std::memory_order_release);
        if(!packet.permitted()) {
            std::ranges::fill(l,0.f);std::ranges::fill(r,0.f);return {S::revoked};
        }
        if(block.canSubmit())authoritative=next;
        return block;
    }
};
}

int main() {
    const auto immutable=wav();
    const auto bytes=immutable;
    constexpr p::Frame start=(p::Frame{1}<<55)+13;
    constexpr p::Range extent{start,start+frames.size()};
    p::Epoch epoch{40};
    auto packet=p::Selection::bind(immutable,extent,48000,epoch,40);
    require(bool(packet)&&packet->extent()==extent&&packet->rate()==48000,"bind exact rendered stereo WAV");

    auto tail=immutable;tail.push_back(0);
    auto corrupt=immutable;corrupt.at(34)=16;
    require(!p::Selection::bind(wav(48000,1),extent,48000,epoch,40) &&
            !p::Selection::bind(wav(44100),extent,48000,epoch,40) &&
            !p::Selection::bind(corrupt,extent,48000,epoch,40) &&
            !p::Selection::bind(tail,extent,48000,epoch,40) &&
            !p::Selection::bind(std::span(immutable).first(12),extent,48000,epoch,40),
            "reject mono/rate/format/header/truncation/trailing data");
    require(!p::Selection::bind(immutable,{extent.begin,extent.begin},48000,epoch,40) &&
            !p::Selection::bind(immutable,{extent.end,extent.begin},48000,epoch,40) &&
            !p::Selection::bind(immutable,{0,48000ULL*180+1},48000,epoch,40) &&
            !p::Selection::bind(immutable,{extent.begin,extent.end-1},48000,epoch,40) &&
            !p::Selection::bind(immutable,extent,48000,epoch,0) &&
            !p::Selection::bind(immutable,extent,48000,epoch,39),"strict bounds and exact grant before any callback");
    std::array<float,4> l{},r{};
    p::Cursor cursor{start};
    Callback callback{*packet,epoch,cursor};
    auto result=callback.pull(l,r);
    require(result.status==S::rendered && result.frames==4 && cursor.next==start+4,"first exact absolute block");
    for(std::size_t i=0;i<l.size();++i) {
        require(l[i]*8388608.0f==frames[i][0]&&r[i]*8388608.0f==frames[i][1],"signed PCM24 exact, independent L/R");
    }
    result=callback.pull(l,r);
    require(result.status==S::ended && result.frames==3 && result.canSubmit() && cursor.next==extent.end &&
            l[0]*8388608.0f==frames[4][0] && r[2]*8388608.0f==frames[6][1] && l.back()==0.f && r.back()==0.f,
            "final partial block zero-fills tail and stops at exclusive end");
    require(callback.pull(l,r).status==S::ended && zero(l)&&zero(r)&&cursor.next==extent.end,
            "subsequent callback is silent, no loop or rewind");

    cursor.next=start-1;l.fill(4.f);r.fill(4.f);
    require(packet->fill(l,r,48000,cursor).status==S::invalidCursor && cursor.next==start-1 && zero(l)&&zero(r),
            "pre-window and checked zero-fill");
    cursor.next=extent.end+1;
    require(packet->fill(l,r,48000,cursor).status==S::invalidCursor && cursor.next==extent.end+1,"past end never clamps");
    cursor.next=start+1;l.fill(2.f);r.fill(2.f);
    require(packet->fill(l,r,44100,cursor).status==S::wrongRate && cursor.next==start+1 && zero(l)&&zero(r),"no resampling or fallback");
    require(packet->fill(l,std::span(r).first(2),48000,cursor).status==S::invalidOutput, "unequal stereo planes dropped");
    require(packet->fill(l,l,48000,cursor).status==S::invalidOutput && zero(l),"overlapping frame planes dropped");
    std::vector<float> huge(p::Selection::maxCallbackFrames+1,91.25f);
    r.fill(5.f);
    require(packet->fill(huge,r,48000,cursor).status==S::invalidOutput && huge.front()==91.25f &&
            huge.back()==91.25f && zero(r) && cursor.next==start+1,"invalid oversize plane is never written");

    std::array<float,24> shared{};
    std::memcpy(shared.data(),immutable.data(),immutable.size());
    const std::span<const char> aliased(reinterpret_cast<const char*>(shared.data()),immutable.size());
    const auto overlap=p::Selection::bind(aliased,extent,48000,epoch,40);
    require(bool(overlap),"valid fixture input aliases a fake output");
    r.fill(5.f);
    require(overlap->fill(std::span(shared).first(4),r,48000,cursor).status==S::invalidOutput &&
            std::ranges::equal(aliased,immutable)&&zero(r),
            "output may not alias even the immutable RIFF header");
    require(overlap->fill(std::span(shared).subspan(11,4),r,48000,cursor).status==S::invalidOutput &&
            std::ranges::equal(aliased,immutable),"output may not alias the actual PCM payload");

    epoch.store(0,std::memory_order_release);
    l.fill(2.f);r.fill(2.f);
    require(packet->fill(l,r,48000,cursor).status==S::revoked&&zero(l)&&zero(r)&&cursor.next==start+1,"revoked block never advances");
    epoch.store(41,std::memory_order_release);
    require(!packet->permitted() && packet->fill(l,r,48000,cursor).status==S::revoked,"generation replacement cannot replay old Play");
    constexpr auto top=std::numeric_limits<p::Frame>::max();
    const auto latest=p::Selection::bind(bytes,{top-7,top},48000,epoch,41);
    require(bool(latest),"last representable half-open timeline extent");
    p::Cursor high{top-2};
    result=latest->fill(l,r,48000,high);
    require(result.status==S::ended&&result.frames==2&&high.next==top&&zero(std::span(l).subspan(2))&&
            r[0]*8388608.0f==frames[5][1],"64-bit endpoint never wraps");
    high.next=top-7;
    Callback late{*latest,epoch,high};
    require(late.pull(l,r,true).status==S::revoked && high.next==top-7 && zero(l)&&zero(r),
            "native submit boundary discards rendered buffer and tentative cursor when grant is revoked");
    require(immutable==bytes,"source bytes unchanged across all attempts");
    std::cout<<"PASS "<<checks<<" stereo selection callback checks\n";
}
