#include "apps/desktop/take_arrangement_preview.hpp"
#include <array>
#include <cstdlib>
#include <iostream>
#include <memory>

namespace x=voxgleam::timeline;
namespace v=voxgleam::desktop::completed_vocal;
namespace a=voxgleam::desktop::take_arrangement_preview;
namespace rec=voxgleam::recording;
namespace raw=rec::raw_input;
namespace {
unsigned checkCount{};
void check(bool ok,const char* why) {
    if(!ok) {std::cerr<<"FAIL "<<why<<'\n';std::exit(1);} ++checkCount;
}
struct Sink final : rec::PrintedTakeSink {
    std::array<std::vector<char>,2> stream;
    std::array<rec::recovery::Sha256,2> digests;
    bool committed{};
    bool appendPackedPairTrack(bool wet,std::span<const char> block) noexcept override try {
        auto& s=stream[wet];s.insert(s.end(),block.begin(),block.end());digests[wet].update(block);return true;
    } catch(...) {return false;}
    rec::TakeStatus publishPair(std::uint64_t frames) noexcept override try {
        for(unsigned i=0;i<2;++i) {
            auto& s=stream[i];
            if(s.size()!=frames*(i+1)*3) return rec::TakeStatus::writeFailed;
            const auto header=rec::pcm24::header(48000,i+1,static_cast<std::uint32_t>(s.size()));
            if(s.size()%2) s.push_back(0);
            s.insert(s.begin(),header.begin(),header.end());
        }
        committed=true;return rec::TakeStatus::published;
    } catch(...) {return rec::TakeStatus::writeFailed;}
    void abandon() noexcept override {committed=false;}
};
constexpr std::array<float,9> mic{.25f,-.5f,.75f,.25f,-.25f,.5f,-.75f,0.f,.125f};
constexpr std::uint64_t deviceStart=(std::uint64_t{1}<<40)+57;
std::optional<v::Pair> sealed(v::Ticket target) {
    raw::Take take;
    const raw::Choice input{1,2,3,48000,1,0};const raw::Observation ready{input,true,true,true};
    const auto lease=take.reserve(input,ready,true);
    check(lease==target.lease && take.prepared(lease,ready),"exact fixture lease");
    auto sink=std::make_shared<Sink>();
    const raw::PrintedVocalProcessor fx{48000,0,sink.get(),[](void*,rec::Samples src,std::span<float> l,std::span<float> r) noexcept {
        for(std::size_t i=0;i<src.size();++i) {l[i]=src[i]*.5f; r[i]=-src[i];}return true;
    }};
    const auto unopened=std::filesystem::canonical(std::filesystem::temp_directory_path())/"vg-arrangement-fixture-memory-only";
    check(take.startPrinted(lease,unopened,ready,fx,sink),"real writer, in-memory file-sink substitute");
    const std::array<rec::Samples,1> lanes{mic};
    check(take.feed(lease,{1,2,deviceStart,lanes,true,false})==raw::Feed::queued && take.stop(lease) &&
          take.feed(lease,{1,2,deviceStart+mic.size(),lanes,true,false})==raw::Feed::stopBoundary,
          "capture and acknowledged common stop");
    const auto done=take.close(lease,raw::Drain::closedAndDrained);
    check(done && sink->committed,"sealed actual typed paired writer receipt");
    auto pair=v::Pair::prepare(target,{target,raw::Drain::closedAndDrained,*done,48000,
                  sink->digests[0].digest(),sink->digests[1].digest()},std::move(sink->stream[0]),std::move(sink->stream[1]));
    check(bool(pair),"Pair applies writer-derived PCM digests");
    return pair;
}
int pcm(const std::vector<char>& wav,std::size_t frame,unsigned channel) {
    const auto at=44u+frame*6u+channel*3u;
    const auto byte=[&](std::size_t i){return int(static_cast<unsigned char>(wav.at(at+i)));};
    const int code=byte(0)+(byte(1)<<8)+(byte(2)<<16);
    return code>=0x800000?code-0x1000000:code;
}
}
int main() {
    const v::Ticket ticket{51,7,1,91};
    auto source=sealed(ticket);
    const auto stamp=a::sourceStamp(*source,ticket);
    check(stamp && stamp->take==51 && stamp->revision==91 && stamp->rate==48000 &&
          stamp->firstFrame==deviceStart && stamp->frames==mic.size(),"proven app-scoped source stamp");
    const std::array catalog{*stamp};
    const std::array clips{x::Clip{12,*stamp,{0,9},2}};
    auto edit=x::Editor::create(48000,clips,catalog);
    check(edit && edit->split(edit->revision(),12,6,catalog)==x::Status::ok,"same-source split");
    check(edit->trim(edit->revision(),12,{3,5},catalog)==x::Status::ok &&
          edit->trim(edit->revision(),13,{7,9},catalog)==x::Status::ok,"two exact trims preserve gaps");
    const auto revision=edit->revision();
    const x::Range window{1,12};
    const auto program=a::materialize(*source,ticket,*edit,revision,window);
    check(program.wet && program.wet->source()==*stamp && program.wet->ticket()==ticket && program.wet->editRevision()==revision &&
          program.wet->extent()==window && program.wet->printed().startFrame==1 &&
          program.wet->printed().audio.left.size()==11 && program.wet->printed().audio.right.size()==11,
          "owning dual-channel materialization preserves project offset and source revision");
    const auto rendered=a::render(*source,ticket,*edit,revision,window);
    check(rendered.status==a::Status::ready && rendered.source==*stamp && rendered.ticket==ticket &&
          rendered.editRevision==revision && rendered.extent==window && rendered.rendered.frames==11 &&
          rendered.rendered.startFrame==1 && rendered.rendered.wav.size()==44+6*11,"existing pure mixer consumes matching arranged Wet");
    // Independent manual values (no playback, resolver or encoder as oracle).
    constexpr int zero=0, p=2097152, q=3145728;
    constexpr std::array l{zero,zero,-p,q,zero,zero,p,-q,zero,zero,zero};
    constexpr std::array r{zero,zero,2*p,-2*q,zero,zero,-2*p,2*q,zero,zero,zero};
    for(std::size_t i=0;i<l.size();++i) {
        const auto sample=program.wet->printed().audio;
        check(sample.left[i]*8388608.f==float(l[i]) && sample.right[i]*8388608.f==float(r[i]),"Wet materialization with leading, interior and trailing exact silence");
        check(pcm(rendered.rendered.wav,i,0)==l[i] && pcm(rendered.rendered.wav,i,1)==r[i],"rendered PCM24 stereo equivalent; no RAW mixed");
    }
    for(x::Frame i=0;i<mic.size();++i) {
        const auto dry=source->at(ticket,v::Lane::rawInput,i),wet=source->at(ticket,v::Lane::printedVocal,i);
        check(dry && wet && dry->left==mic[i] && dry->right==mic[i] && wet->left==mic[i]*.5f && wet->right==-mic[i],"original immutable linked Pair untouched");
    }
    auto stale=ticket;++stale.lease;
    check(!a::sourceStamp(*source,stale) && a::render(*source,stale,*edit,revision,window).status==a::Status::unavailableSource,
          "lease identity checked even though stamp would otherwise look the same");
    auto otherMount=ticket;++otherMount.owner;
    auto another=sealed(otherMount);
    check(a::render(*another,otherMount,*edit,revision,window).status==a::Status::unavailableSource,
          "same source shape and samples from another sealed owner are not substituted");
    auto changedVersion=ticket;++changedVersion.savedVersion;
    auto revisedPair=sealed(changedVersion);
    check(a::render(*revisedPair,changedVersion,*edit,revision,window).status==a::Status::unavailableSource,
          "same owner's newer saved take cannot satisfy an earlier arrangement");
    auto wrongRate=*stamp;wrongRate.rate=44100;
    const std::array wrongCatalog{wrongRate};
    const std::array wrongClips{x::Clip{1,wrongRate,{0,1},1}};
    const auto rateEdit=x::Editor::create(44100,wrongClips,wrongCatalog);
    check(rateEdit && a::render(*source,ticket,*rateEdit,rateEdit->revision(),window).status==a::Status::unavailableSource,
          "no sample-rate conversion even for coincident timeline shapes");
    const auto reject=[&](x::Range span){auto out=a::render(*source,ticket,*edit,revision,span);
        check(out.status==a::Status::invalidExtent && out.rendered.wav.empty(),"reject invalid extent with no partial output");};
    reject({3,3});reject({7,4});reject({0,48000*180ull+1});reject({4,12});reject({1,8});
    auto empty=x::Editor::create(48000,{},catalog);
    check(a::render(*source,ticket,*empty,empty->revision(),window).status==a::Status::emptyArrangement,"empty arrangement does not create silent pseudo-output");
    std::stop_source stop;stop.request_stop();
    check(a::render(*source,ticket,*edit,revision,window,stop.get_token()).status==a::Status::cancelled,"cancel before any materialization");
    check(edit->undo(revision,catalog)==x::Status::ok &&
          a::render(*source,ticket,*edit,revision,window).status==a::Status::staleEdit,"old render gesture rejected after Undo");
    const auto undone=a::render(*source,ticket,*edit,edit->revision(),window);
    check(undone.status==a::Status::ready && pcm(undone.rendered.wav,5,0)==-1048576 &&
          pcm(undone.rendered.wav,5,1)==2097152,"Undo restores the selected clip's actual sound at its exact original start");
    const std::array high{x::Clip{13,*stamp,{5,7},x::maxFrame-2}};
    const auto highEdit=x::Editor::create(48000,high,catalog);
    const auto precise=a::render(*source,ticket,*highEdit,highEdit->revision(),{x::maxFrame-3,x::maxFrame});
    check(precise.status==a::Status::ready && precise.rendered.startFrame==x::maxFrame-3 &&
          pcm(precise.rendered.wav,0,0)==0 && pcm(precise.rendered.wav,1,0)==p && pcm(precise.rendered.wav,2,0)==-q,
          "small extent at highest frame safely retains exact origin and placement");
    std::cout<<checkCount<<" sealed single-source arrangement Wet checks passed\n";
}
