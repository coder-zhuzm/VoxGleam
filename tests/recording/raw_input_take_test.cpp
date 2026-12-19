#include "core/recording/raw_input_take.hpp"
#include <fstream>
#include <iostream>
#include <iterator>
#include <random>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {
using namespace voxgleam::recording;
using namespace raw_input;
namespace fs=std::filesystem;

void verify(bool expected,const char* label) {
    if(!expected) throw std::runtime_error(label);
}
struct Temp {
    fs::path path;
    Temp() {
        const auto parent=fs::canonical(fs::temp_directory_path());
        std::random_device random;
        for(unsigned tries=0;tries<8;++tries) {
            auto candidate=parent/("voxgleam-raw-input-"+std::to_string(random()));
            if(fs::create_directory(candidate)) {path=std::move(candidate); return;}
        }
        throw std::runtime_error("cannot isolate test path");
    }
    ~Temp() {
        if(!path.empty()) {std::error_code e; fs::remove_all(path,e);}
    }
};
struct Input {
    const Choice choice{101,4,2,44100,2,1};
    const Observation good{choice,true,true,true};
    const std::vector<float> lane0{.25f,.25f,.25f,.25f,.25f};
    const std::vector<float> lane1{.5f,-.5f,2.f,-2.f,0.f};
    const std::vector<float> tail{0.0f,-.25f,.25f};
    const std::array<Samples,2> first{lane0,lane1};
    const std::array<Samples,2> next{tail,tail};
    static constexpr Id origin=(Id{1}<<36)+3;
    Packet packet(Id stamp,std::span<const Samples> block) const {
        return {choice.input,choice.incarnation,stamp,block,true,false};
    }
    Id open(Take& take) const {
        const auto lease=take.reserve(choice,good,true);
        verify(lease && take.prepared(lease,good),"usable input-only lease");
        return lease;
    }
};
std::uint32_t word(const std::vector<unsigned char>& b,std::size_t i,std::size_t bytes) {
    std::uint32_t n=0;
    for(std::size_t j=0;j<bytes;++j) n|=std::uint32_t(b.at(i+j)) << (8*j);
    return n;
}


std::vector<unsigned char> readWav(const fs::path& p) {
    std::ifstream f(p,std::ios::binary);
    verify(bool(f),"expected WAV can be read");
    return {std::istreambuf_iterator<char>(f),{}};
}

// A real post-chain signal on both lanes; deliberately no effects return.
// If Wet were secretly returns-only this fixture would produce silence.
struct Processor {
    unsigned blocks{};
    unsigned failOn{}, omitRightOn{};
    PrintedVocalProcessor config(unsigned rate) noexcept {
        return {rate,0u,this,[](void* ctx,Samples raw,std::span<float> l,std::span<float> r) noexcept {
            auto& p=*static_cast<Processor*>(ctx);
            ++p.blocks;
            if(p.blocks==p.failOn) return false;
            for(std::size_t i=0;i<raw.size();++i) {
                l[i]=raw[i]*.5f;
                if(p.blocks!=p.omitRightOn || i+1!=raw.size()) r[i]=-raw[i]*.25f;
            }
            return true;
        }};
    }
};
struct PairSink final : PrintedTakeSink {
    unsigned rawBytes{},wetBytes{},publishes{},abandons{};
    bool breakWet{};
    TakeStatus appendResult{TakeStatus::published};
    bool appendPackedPairTrack(bool wet,std::span<const char> bytes) noexcept override {
        if(wet && breakWet) return false;
        (wet?wetBytes:rawBytes)+=static_cast<unsigned>(bytes.size());
        return true;
    }
    TakeStatus publishPair(std::uint64_t frames) noexcept override {
        ++publishes;
        return frames==rawBytes/3 && frames==wetBytes/6?appendResult:TakeStatus::writeFailed;
    }
    void abandon() noexcept override { ++abandons; }
};
struct OnlyRawSink final : RawTakeSink {
    bool appendPacked(std::span<const char>) noexcept override {return false;}
    TakeStatus publishRaw(std::uint64_t) noexcept override {return TakeStatus::writeFailed;}
    void abandon() noexcept override {}
};
void printed(const fs::path& parent) {
    const std::array<float,3> first{0.f,.5f,0.f}, second{0.f,-.5f,0.f};
    const std::array<float,3> reject{.125f,.125f,.125f};
    const std::array<Samples,2> a{reject,first}, b{reject,second};
    for(const auto rate:{44100u,48000u}) {
        const Choice device{412,3,9,rate,2,1};
        const Observation exact{device,true,true,true};
        Take take;
        const auto open=[&] {
            const auto id=take.reserve(device,exact,true);
            verify(id && take.prepared(id,exact),"printed mode fresh device lease");
            return id;
        };
        const auto packet=[&](Id frame,std::span<const Samples> spans) {
            return Packet{device.input,device.incarnation,frame,spans,true,false};
        };
        constexpr Id firstFrame=(Id{1}<<40)+11;
        const auto publish=[&](Id id) {
            verify(take.feed(id,packet(firstFrame,a))==Feed::queued,"paired block one");
            take.service(id);
            verify(take.feed(id,packet(firstFrame+3,b))==Feed::queued &&
                   take.stop(id) &&
                   take.feed(id,packet(firstFrame+6,a))==Feed::stopBoundary,"same source STOP");
            verify(!take.close(id,Drain::unknown),"no pair without positive drain");
            const auto result=take.close(id,Drain::closedAndDrained);
            verify(result && result->completion==Phase::sealed && result->writer.status==TakeStatus::published &&
                   result->writer.frames==6 && result->firstFrame==firstFrame && result->endFrame==firstFrame+6,
                   "same exact pair source interval");
            return result->kind;
        };

        const auto base=parent/std::to_string(rate);
        verify(fs::create_directory(base),"fixture-only path");
        const auto rawDest=base/"raw-only";
        auto id=open();
        verify(take.start(id,rawDest,exact) && publish(id)==RecordingKind::rawOnly,"legacy RAW mode");
        Processor p;
        const auto dst=base/"raw-and-printed";
        id=open();
        auto bad=p.config(rate);
        bad.latencyFrames.reset();
        verify(!take.startPrinted(id,dst,exact,bad),"unknown fixed delay must not be accepted");
        bad.latencyFrames=1;
        verify(!take.startPrinted(id,dst,exact,bad),"nonzero fixed delay must not become unaligned WAVs");
        bad=p.config(rate);
        ++bad.sampleRate;
        verify(!take.startPrinted(id,dst,exact,bad),"processor rate must match physical capture");
        bad=p.config(rate);
        bad.process=nullptr;
        verify(!take.startPrinted(id,dst,exact,bad) && take.phase(id)==Phase::ready &&
               std::distance(fs::directory_iterator(base),fs::directory_iterator{})==1,
               "missing rack output cannot leave a staging or public artifact");
        verify(take.startPrinted(id,dst,exact,p.config(rate)) && !fs::exists(dst) &&
               publish(id)==RecordingKind::rawAndPrintedVocal && p.blocks==2,"strictly two paired callbacks");
        const auto raw=readWav(dst/"raw.wav");
        const auto wet=readWav(dst/"wet.wav");
        verify(raw==readWav(rawDest/"raw.wav") &&
               first==std::array<float,3>{0.f,.5f,0.f} && second==std::array<float,3>{0.f,-.5f,0.f},
               "raw samples and PCM are independent of the rack");
        verify(std::distance(fs::directory_iterator(dst),fs::directory_iterator{})==2 &&
               word(raw,22,2)==1 && word(wet,22,2)==2 &&
               word(wet,24,4)==rate && word(wet,34,2)==24 && word(wet,40,4)==36,
               "only mono RAW and stereo PCM24 processed vocal");
        for(std::size_t i=0;i<6;++i) {
            const auto l=i==1?0x200000u:i==4?0xe00000u:0u;
            const auto r=i==1?0xf00000u:i==4?0x100000u:0u;
            verify(word(wet,44+6*i,3)==l && word(wet,47+6*i,3)==r,
                   "post-chain vocal in both wet lanes with observed zero-latency impulse positions");
        }

        // After one healthy block, incomplete output or a rack failure
        // invalidates the whole group; no stale reused audio is published.
        for(bool omitRight:{false,true}) {
            Processor broken;
            if(omitRight) broken.omitRightOn=2;
            else broken.failOn=2;
            id=open();
            const auto noPair=base/(omitRight?"short-render":"rack-error");
            verify(take.startPrinted(id,noPair,exact,broken.config(rate)) &&
                   take.feed(id,packet(firstFrame,a))==Feed::queued,
                   "healthy prefix followed by bad rack output");
            take.service(id);
            verify(take.feed(id,packet(firstFrame+3,b))==Feed::rejected && !take.stop(id),
                   "no rescue via stale or missing processed data");
            const auto fail=take.close(id,Drain::closedAndDrained);
            verify(fail && fail->kind==RecordingKind::rawAndPrintedVocal &&
                   fail->completion==Phase::processorFailed && !fail->writer.frames &&
                   !fs::exists(noPair),"no partial group from failed rack output");
        }
        p={};
        id=open();
        const auto gap=base/"gap";
        verify(take.startPrinted(id,gap,exact,p.config(rate)) &&
               take.feed(id,packet(firstFrame,a))==Feed::queued && take.stop(id) &&
               take.feed(id,packet(firstFrame+4,b))==Feed::rejected && p.blocks==1,
               "gap rejected even at stop boundary, before DSP");
        const auto discontinuous=take.close(id,Drain::closedAndDrained);
        verify(discontinuous && discontinuous->writer.status==TakeStatus::frameGap && !fs::exists(gap),
               "gap not silently shortened");
        verify(std::distance(fs::directory_iterator(base),fs::directory_iterator{})==2,
               "failed pairs leave no extra files in this fixture");
    }

    const Choice device{412,3,9,48000,2,1};
    const Observation exact{device,true,true,true};
    const auto dst=parent/"native-pair";
    for(int fault:{0,1,2}) {
        Take take;
        Processor p;
        auto sink=std::make_shared<PairSink>();
        sink->breakWet=fault==1;
        if(fault==2) sink->appendResult=TakeStatus::destinationExists;
        const auto id=take.reserve(device,exact,true);
        verify(id && take.prepared(id,exact) && take.startPrinted(id,dst,exact,p.config(48000),sink) &&
               take.feed(id,{device.input,device.incarnation,21,a,true,false})==Feed::queued,
               "staged native pair");
        verify(sink->rawBytes==0 && sink->wetBytes==0 && !sink->publishes,"no I/O from input callback");
        verify(take.stop(id) &&
               take.feed(id,{device.input,device.incarnation,24,b,true,false})==Feed::stopBoundary,
               "one native stop");
        const auto done=take.close(id,Drain::closedAndDrained);
        if(fault==0) verify(done && done->writer.status==TakeStatus::published &&
                            done->kind==RecordingKind::rawAndPrintedVocal && sink->rawBytes==9 &&
                            sink->wetBytes==18 && sink->publishes==1 && !sink->abandons,"publish both once");
        else if(fault==1) verify(done && done->writer.status==TakeStatus::writeFailed &&
                                 !sink->publishes && sink->abandons==1,"second stem I/O error cancels the pair");
        else verify(done && done->writer.status==TakeStatus::destinationExists &&
                    !done->writer.frames && sink->publishes==1 && sink->abandons==1,"no replacement or success");
        verify(!fs::exists(dst),"descriptor backend does not use pathname fallback");
    }
    auto rawSink=std::make_shared<OnlyRawSink>();
    auto pairSink=std::make_shared<PairSink>();
    const auto noFallback=[&](Tracks tracks,bool recover,std::shared_ptr<RawTakeSink> raw,
                             std::shared_ptr<PrintedTakeSink> pair) {
        StemTake take(dst,{48000,std::nullopt,tracks,recover},std::move(raw),std::move(pair));
        verify(take.status()==TakeStatus::badConfig && !fs::exists(dst),"explicit sink scope");
    };
    noFallback({true,false,true,false},false,rawSink,{});
    noFallback({true,false,false,false},false,{},pairSink);
    noFallback({true,false,true,true},false,{},pairSink);
    noFallback({true,false,true,false},true,{},pairSink);
    noFallback({true,false,true,false},false,rawSink,pairSink);
}
}

int main() try {
    Temp t;
    Take take;
    Input mic;
    const auto good=mic.good;
    auto denied=good;
    denied.existingSystemPermission=false;
    auto replaced=good;
    ++replaced.input.incarnation;
    auto wrongFormat=good;
    wrongFormat.nativePlanarFloat32=false;
    auto wrongRate=good;
    ++wrongRate.input.rate;
    auto foreign=good;
    foreign.input.input=0;
    verify(!take.reserve(mic.choice,good,false) && !take.reserve(mic.choice,denied,true) &&
           !take.reserve(mic.choice,replaced,true) && !take.reserve(mic.choice,wrongFormat,true) &&
           !take.reserve(mic.choice,wrongRate,true) && !take.reserve(mic.choice,foreign,true),
           "manual consent, system permission, identity, exact rate and format are separate");
    const auto approval=take.reserve(mic.choice,good,true);
    verify(approval && !take.prepared(approval,replaced) && take.phase(approval)==Phase::wrongInput &&
           !take.start(approval,t.path/"unverified",good) &&
           take.feed(approval,mic.packet(mic.origin,mic.first))==Feed::ignored,"re-enumerated input did not inherit approval");
    verify(!take.close(approval,Drain::unknown) && !take.reserve(mic.choice,good,true),"uncertain close releases input");
    const auto rejected=take.close(approval,Drain::closedAndDrained);
    verify(rejected && rejected->completion==Phase::wrongInput &&
           take.phase(approval)==Phase::idle,"exact rejected-handoff drain, final cause retained");
    auto id=mic.open(take);
    verify(!take.start(id,t.path/"no-grant",denied) &&
           take.phase(id)==Phase::revoked && !fs::exists(t.path/"no-grant"),"fresh system permission not read");
    verify(bool(take.close(id,Drain::closedAndDrained)),"close after lost permission");

    id=mic.open(take);
    const auto dest=t.path/"raw-stem";
    verify(!take.start(id-1,dest,good) && !take.start(id,"relative-path",good) &&
           !take.start(id,t.path/"absent"/"raw-stem",good) && !take.start(id,t.path,good),"refuse stale or unsafe path");
    verify(take.start(id,dest,good) && !fs::exists(dest) && take.phase(id)==Phase::capturing,"start private file only");
    take.revoke(id-1);
    verify(take.feed(id-1,mic.packet(mic.origin,mic.first))==Feed::ignored &&
           take.feed(id,mic.packet(mic.origin,mic.first))==Feed::queued,"no stale callback admitted");
    take.service(id);
    verify(take.feed(id,mic.packet(mic.origin+5,mic.next))==Feed::queued && take.stop(id) &&
           take.feed(id,mic.packet(mic.origin+8,mic.next))==Feed::stopBoundary &&
           take.phase(id)==Phase::sealed,"authoritative input stop boundary");
    verify(!take.close(id+1,Drain::closedAndDrained) && !take.close(id,Drain::unknown) &&
           !fs::exists(dest),"refuse unverified shutdown publication");
    const auto saved=take.close(id,Drain::closedAndDrained);
    verify(saved && saved->completion==Phase::sealed && saved->writer.status==TakeStatus::published && saved->firstFrame==mic.origin &&
           saved->endFrame==mic.origin+8 && saved->writer.frames==8 &&
           saved->writer.clippedSamples==std::array<std::uint64_t,4>{2,0,0,0},"accurate frames and clipping");
    verify(fs::is_regular_file(dest/"raw.wav") &&
           std::distance(fs::directory_iterator(dest),fs::directory_iterator{})==1,"RAW only");
    std::ifstream wav(dest/"raw.wav",std::ios::binary);
    const std::vector<unsigned char> bytes{std::istreambuf_iterator<char>(wav),{}};
    verify(bytes.size()==68 && word(bytes,22,2)==1 && word(bytes,24,4)==44100 &&
           word(bytes,34,2)==24 && word(bytes,40,4)==24,"exact mono PCM24 header");
    const std::array<std::uint32_t,8> expected{4194304,12582912,8388607,8388608,0,0,14680064,2097152};
    for(unsigned i=0;i<expected.size();++i)
        verify(word(bytes,44+3*i,3)==expected[i],"exact selected lane PCM, raw index or samples altered");

    auto nope=[&](unsigned i,auto inject,TakeStatus why) {
        const auto failure=t.path/("case-"+std::to_string(i));
        const auto lease=mic.open(take);
        verify(take.start(lease,failure,good),"new take after verified drain");
        inject(lease);
        const auto result=take.close(lease,Drain::closedAndDrained);
        verify(result && result->writer.status==why && !result->writer.frames &&
               !result->firstFrame && !result->endFrame &&
               !fs::exists(failure),"invalid take left a published artifact or incorrect reason");
    };
    nope(0,[&](Id l){
        auto p=mic.packet(mic.origin,mic.first); ++p.input;
        verify(take.feed(l,p)==Feed::rejected && take.phase(l)==Phase::wrongInput,"wrong input identity");
    }, TakeStatus::cancelled);
    nope(1,[&](Id l){
        verify(take.feed(l,mic.packet(mic.origin,mic.first))==Feed::queued && take.stop(l),"stop request");
        verify(take.feed(l,mic.packet(mic.origin+6,mic.next))==Feed::rejected && take.phase(l)==Phase::frameGap,
               "stop cannot conceal lost tail frames");
    }, TakeStatus::frameGap);
    nope(2,[&](Id l){
        verify(take.stop(l) && take.feed(l,mic.packet(mic.origin,mic.first))==Feed::stopBoundary,
               "stop before first samples");
    }, TakeStatus::noFrames);
    nope(3,[&](Id l){
        verify(take.feed(l,mic.packet(mic.origin,mic.first))==Feed::queued,"start before device event");
        std::thread drop([&]{take.revoke(l);});
        drop.join();
        verify(take.feed(l,mic.packet(mic.origin+5,mic.next))==Feed::ignored &&
               !take.stop(l) && !take.close(l,Drain::unknown) && !take.reserve(mic.choice,good,true),"revocation gate");
    }, TakeStatus::cancelled);
    nope(4,[&](Id l){
        verify(take.feed(l,mic.packet(mic.origin,mic.first))==Feed::queued && take.stop(l) &&
               take.feed(l,mic.packet(mic.origin+5,mic.next))==Feed::stopBoundary,"stop before fault");
        take.revoke(l);
    }, TakeStatus::cancelled);
    nope(5,[&](Id l){
        auto p=mic.packet(mic.origin,mic.first);
        p.capture=p.capture.first(1);
        verify(take.feed(l,p)==Feed::rejected && take.phase(l)==Phase::invalidBlock,"channel mismatch did not halt");
    }, TakeStatus::invalidBlock);
    nope(6,[&](Id l){
        for(unsigned i=0;i<StemTake::queueBlocks;++i)
            verify(take.feed(l,mic.packet(mic.origin+i*5,mic.first))==Feed::queued,"writer queue setup");
        verify(take.feed(l,mic.packet(mic.origin+StemTake::queueBlocks*5,mic.first))==Feed::rejected &&
               take.phase(l)==Phase::writeFailed,"queue full must not truncate");
    }, TakeStatus::queueFull);
    nope(7,[&](Id l){
        auto p=mic.packet(mic.origin,mic.first);
        p.timeKnown=false;
        verify(take.feed(l,p)==Feed::rejected,"unverified source timestamps");
    }, TakeStatus::frameGap);
    verify(std::distance(fs::directory_iterator(t.path),fs::directory_iterator{})==1,
           "failed takes left private files");
    std::cout<<"PASS raw input only: consent, exact native observation/rate/identity, no-output WAV, stale epochs, "
                "close quarantine, gaps, revoke, queue ceiling, exact PCM24\n";
    printed(t.path);
    std::cout<<"PASS paired vocals: physical RAW unchanged, same-callback full Wet, zero-latency impulse, "
                "failed processing and gaps expose no files, explicit native pair publication\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
