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
    return 0;
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
