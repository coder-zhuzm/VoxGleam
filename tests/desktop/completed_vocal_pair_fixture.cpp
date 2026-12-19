#include "apps/desktop/completed_vocal_pair.hpp"
#include <cstdlib>
#include <iostream>
#include <memory>

namespace view=voxgleam::desktop::completed_vocal;
namespace rec=voxgleam::recording;
namespace raw=rec::raw_input;
namespace {
unsigned checks{};
void check(bool ok,const char* label) {
    if (!ok) { std::cerr<<"FAIL "<<label<<'\n'; std::exit(1); } ++checks;
}
// Test-only disk-consumer substitute. Its hashes are taken at the real writer
// output, never from the WAVs handed to the presenter. No device or files.
struct Sink final : rec::PrintedTakeSink {
    std::array<std::vector<char>,2> bytes;
    std::array<rec::recovery::Sha256,2> hashes;
    bool published{};
    bool appendPackedPairTrack(bool wet,std::span<const char> pcm) noexcept override {
        try { hashes[wet].update(pcm); bytes[wet].insert(bytes[wet].end(),pcm.begin(),pcm.end()); return true; }
        catch (...) { return false; }
    }
    rec::TakeStatus publishPair(std::uint64_t frames) noexcept override {
        try {
            for (unsigned j=0;j<2;++j) {
                auto& b=bytes[j]; if (b.size()!=frames*(1+j)*3u) return rec::TakeStatus::writeFailed;
                auto h=rec::pcm24::header(48000,j+1,static_cast<std::uint32_t>(b.size()));
                if (b.size()%2) b.push_back(0);
                b.insert(b.begin(),h.begin(),h.end());
            }
            published=true; return rec::TakeStatus::published;
        } catch (...) { return rec::TakeStatus::writeFailed; }
    }
    void abandon() noexcept override { published=false; }
};
}
int main() {
    raw::Take take;
    const raw::Choice c{42,1,2,48000,1,0}; const raw::Observation obs{c,true,true,true};
    const auto id=take.reserve(c,obs,true); check(id && take.prepared(id,obs),"explicit prepared capture");
    auto sink=std::make_shared<Sink>();
    const raw::PrintedVocalProcessor processor{48000,0,sink.get(),[](void*,rec::Samples input,std::span<float> l,std::span<float> r) noexcept {
        for (std::size_t i=0;i<input.size();++i) { l[i]=input[i]*0.5f; r[i]=-input[i]; } return true;
    }};
    check(take.startPrinted(id,std::filesystem::canonical(std::filesystem::temp_directory_path())/"isolated-fixture-take",obs,processor,sink),"start real printed mode");
    const std::array<float,3> input{.125f,-.5f,.75f}; const std::array<rec::Samples,1> lanes{input};
    check(take.feed(id,{c.input,c.incarnation,701,lanes,true,false})==raw::Feed::queued,"queue actual PCM");
    check(take.stop(id) && take.feed(id,{c.input,c.incarnation,704,lanes,true,false})==raw::Feed::stopBoundary,"same stop frame");
    const auto d=take.close(id,raw::Drain::closedAndDrained); check(d && sink->published,"real group completion");
    const view::Ticket t{10,20,id,40};
    const view::Receipt good{t,raw::Drain::closedAndDrained,*d,48000,sink->hashes[0].digest(),sink->hashes[1].digest()};
    const auto base=sink->bytes;
    auto load=[&](const view::Receipt& r){return view::Pair::prepare(t,r,base[0],base[1]);};
    auto pair=load(good); check(bool(pair),"accept authentic intact pair");
    const auto clock=pair->timeline(t);
    check(clock && clock->firstFrame==701 && clock->frames==3 && clock->rate==48000,"one common timebase");
    for (unsigned i=0;i<input.size();++i) {
        auto wet=pair->at(t,view::Lane::printedVocal,i),dry=pair->at(t,view::Lane::rawInput,i);
        check(wet && dry && wet->left==input[i]*.5f && wet->right==-input[i] &&
              dry->left==input[i] && dry->right==input[i],"same requested frame; stereo preserved");
    }
    check(!pair->at(t,view::Lane::printedVocal,3),"half-open EOF");
    auto reject=[&](auto mutate){auto r=good;mutate(r);check(!load(r),"reject mismatched receipt");};
    reject([](auto& r){++r.ticket.owner;}); reject([](auto& r){++r.ticket.intent;});
    reject([](auto& r){++r.ticket.lease;}); reject([](auto& r){++r.ticket.savedVersion;});
    reject([](auto& r){++r.finished.lease;}); reject([](auto& r){r.drain=raw::Drain::unknown;});
    reject([](auto& r){r.finished.kind=raw::RecordingKind::rawOnly;});
    reject([](auto& r){r.finished.completion=raw::Phase::revoked;});
    reject([](auto& r){r.finished.writer.status=rec::TakeStatus::publishFailed;});
    reject([](auto& r){r.finished.writer.frames=0;}); reject([](auto& r){--r.finished.endFrame;});
    reject([](auto& r){r.finished.firstFrame=r.finished.endFrame+1;});
    reject([](auto& r){r.rate=44100;}); reject([](auto& r){r.rate=96000;});
    reject([](auto& r){r.rawPcmSha.clear();}); reject([](auto& r){r.wetPcmSha[2]='!';});
    reject([](auto& r){r.finished.writer.frames=48000ull*181;r.finished.endFrame=r.finished.firstFrame+r.finished.writer.frames;});
    auto invalid=[&](auto mutate){auto b=base;mutate(b);check(!view::Pair::prepare(t,good,std::move(b[0]),std::move(b[1])),"reject invalid snapshot");};
    invalid([](auto& b){b[0].clear();}); invalid([](auto& b){b[1].clear();});
    invalid([](auto& b){std::swap(b[0],b[1]);}); invalid([](auto& b){b[0].back()=1;});
    invalid([](auto& b){b[1][44]^=1;}); invalid([](auto& b){b[0][43]^=1;});
    invalid([](auto& b){b[1].pop_back();}); invalid([](auto& b){b[1][22]=1;});
    auto next=t; ++next.savedVersion;
    check(!pair->timeline(next) && !pair->at(next,view::Lane::rawInput,0),"late after new save");
    check(!pair->timeline({}) && !view::Pair::prepare({},good,base[0],base[1]),"closed view");
    std::stop_source stop; stop.request_stop();
    check(!view::Pair::prepare(t,good,base[0],base[1],stop.get_token()),"cancelled job");
    check(base==sink->bytes,"original recording unchanged");
    std::cout<<checks<<" completed-vocal-pair checks passed\n";
}
