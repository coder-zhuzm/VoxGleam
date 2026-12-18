#include "core/recording/windows_staged_raw_sink.hpp"
#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <random>
#include <stdexcept>
#include <vector>

namespace {
namespace rec=voxgleam::recording;
namespace raw=rec::raw_input;
namespace win=rec::windows_staged_raw_fixture;
namespace st=rec::windows_raw_stage;
namespace fs=std::filesystem;
void need(bool ok,const char* why) {if(!ok)throw std::runtime_error(why);}
struct Temp {
    fs::path root;
    Temp() {
        const auto parent=fs::canonical(fs::temp_directory_path());
        for(unsigned i=0;i<8;++i) {
            auto p=parent/("vg-win-sink-"+std::to_string(std::random_device{}()));
            if(fs::create_directory(p)) {root=std::move(p);return;}
        }
        throw std::runtime_error("private fixture directory unavailable");
    }
    ~Temp() { if(!root.empty()) { std::error_code e;fs::remove_all(root,e); } }
};
st::detail::Handle pin(const fs::path& root) {
    return st::detail::Handle(CreateFileW(root.c_str(),FILE_READ_ATTRIBUTES|FILE_LIST_DIRECTORY|
        FILE_ADD_FILE|FILE_TRAVERSE|SYNCHRONIZE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
        nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
}
std::vector<unsigned char> read(const fs::path& path) {
    std::ifstream f(path,std::ios::binary);need(bool(f),"published file missing");
    return {std::istreambuf_iterator<char>(f),std::istreambuf_iterator<char>()};
}
std::size_t entries(const fs::path& path) {
    return std::distance(fs::directory_iterator(path),fs::directory_iterator{});
}
constexpr std::uint64_t origin=(1ull<<42)+11;
struct Feed {
    const raw::Choice choice;
    const raw::Observation seen;
    const std::array<float,5> other{.25f,.25f,.25f,.25f,.25f};
    const std::array<float,5> source{.5f,-.5f,2.f,-2.f,0.f};
    explicit Feed(unsigned rate):choice{1,7,4,rate,2,1},seen{choice,true,true,true}{}
    raw::Id ready(raw::Take& take) const {
        const auto lease=take.reserve(choice,seen,true);
        need(lease && take.prepared(lease,seen),"cannot arm native-rate take fixture");
        return lease;
    }
    raw::Feed send(raw::Take& take,raw::Id lease,unsigned stamp,unsigned n,unsigned offset=0) const {
        const std::array<rec::Samples,2> channels{rec::Samples(other).subspan(offset,n),rec::Samples(source).subspan(offset,n)};
        return take.feed(lease,{choice.input,choice.incarnation,origin+stamp,channels,true,false});
    }
    void seal(raw::Take& take,raw::Id lease,unsigned frames) const {
        need(send(take,lease,0,2)==raw::Feed::queued,"first packet input");
        take.service(lease);
        need(send(take,lease,2,frames-2,2)==raw::Feed::queued && take.stop(lease),"second packet then Stop");
        need(send(take,lease,frames,1)==raw::Feed::stopBoundary,"exact half-open Stop boundary");
        take.service(lease); // all bytes staged before testing revoke at the actual commit gate
        need(!take.close(lease,raw::Drain::unknown),"uncertain close released the take");
    }
};
using bytes=std::vector<unsigned char>;
bytes independentMono(unsigned rate,unsigned frames) {
    const auto n=frames*3u;
    const auto r0=static_cast<unsigned char>(rate==44100?0x44:0x80);
    const auto r1=static_cast<unsigned char>(rate==44100?0xac:0xbb);
    const auto b0=static_cast<unsigned char>(rate==44100?0xcc:0x80);
    const auto b1=static_cast<unsigned char>(rate==44100?0x04:0x32);
    bytes out{'R','I','F','F',static_cast<unsigned char>(36+n+(n&1)),0,0,0,'W','A','V','E',
        'f','m','t',' ',16,0,0,0,1,0,1,0,r0,r1,0,0,b0,b1,2,0,3,0,24,0,
        'd','a','t','a',static_cast<unsigned char>(n),0,0,0,
        0,0,0x40,0,0,0xc0,0xff,0xff,0x7f,0,0,0x80};
    if(frames==5) out.insert(out.end(),{0,0,0,0});
    return out;
}
void verifyStereo(const fs::path& folder) {
    constexpr std::array<float,3> left{.5f,-.5f,0.f},right{.25f,-.25f,0.f};
    rec::StemTake take(folder,{48000,origin,{false,false,true,false},false});
    need(take.push({origin,3,{},{},{left,right},{}}) &&
         take.finish(origin+3).status==rec::TakeStatus::published,"existing stereo writer failed");
    const bytes gold{'R','I','F','F',54,0,0,0,'W','A','V','E','f','m','t',' ',16,0,0,0,1,0,2,0,
        0x80,0xbb,0,0,0,0x65,4,0,6,0,24,0,'d','a','t','a',18,0,0,0,
        0,0,0x40,0,0,0x20,0,0,0xc0,0,0,0xe0,0,0,0,0,0,0};
    need(read(folder/"wet.wav")==gold,"existing stereo PCM24 golden mismatch");
}
void parity(const fs::path& root,unsigned rate,unsigned n) {
    const Feed input(rate);
    const auto old=root/("plain-"+std::to_string(rate));
    const auto newer=root/("staged-"+std::to_string(rate));
    need(fs::create_directory(newer),"private stage take directory");
    raw::Take legacy,candidate;
    const auto first=input.ready(legacy), second=input.ready(candidate);
    const auto alive=std::make_shared<std::atomic_bool>(true);
    const auto directory=pin(newer);
    need(bool(directory) && legacy.start(first,old,input.seen) &&
         win::startInjected(candidate,second,newer,input.seen,{directory.get(),alive}),
         "existing or staged sink did not start");
    input.seal(legacy,first,n);
    input.seal(candidate,second,n);
    need(!fs::exists(old/"raw.wav") && !fs::exists(newer/"raw.wav"),"WAV published before confirmed drain");
    const auto a=legacy.close(first,raw::Drain::closedAndDrained);
    const auto b=candidate.close(second,raw::Drain::closedAndDrained);
    *alive=false; // withdrawal after admitted rename cannot undo the committed RAW
    need(a && b && a->writer.status==rec::TakeStatus::published &&
         b->writer.status==rec::TakeStatus::published &&
         b->firstFrame==origin && b->endFrame==origin+n && b->writer.frames==n &&
         a->writer.clippedSamples==b->writer.clippedSamples && b->writer.clippedSamples[0]==2,
         "staged stop/clock/clip receipt differed from existing writer");
    const auto expected=independentMono(rate,n);
    need(read(old/"raw.wav")==expected && read(newer/"raw.wav")==expected && entries(newer)==1,
         "mono byte parity, RIFF sizes, exact source lane, or odd data padding mismatch");
}
void revokeAtAdmission(const fs::path& root) {
    const auto path=root/"revoke-after-flush";
    need(fs::create_directory(path),"private deferred admission directory");
    const auto handle=pin(path);
    const auto alive=std::make_shared<std::atomic_bool>(true);
    const Feed mic(48000);
    raw::Take take;
    const auto id=mic.ready(take);
    unsigned called{};
    bool stillPrivate{};
    need(bool(handle) && win::startInjected(take,id,path,mic.seen,{handle.get(),alive,[&]{
        ++called;
        stillPrivate=!fs::exists(path/"raw.wav") && entries(path)==1;
        *alive=false; // withdraw precisely at the final post-Flush decision
    }}),"cannot arm late admission fixture");
    mic.seal(take,id,5);
    need(!called && !fs::exists(path/"raw.wav"),"uncertain drain reached publication admission");
    const auto refused=take.close(id,raw::Drain::closedAndDrained);
    need(called==1 && stillPrivate && refused && refused->writer.status==rec::TakeStatus::publishFailed &&
         !refused->writer.frames && entries(path)==0,"post-Flush revocation still published or lost its private cleanup");
    std::puts("PASS staged native Flush reached final admission; withdrawal prevented NT rename and retired the owned stage");
}
void negatives(const fs::path& root) {
    const Feed mic(48000);
    const auto tryCase=[&](const char* name,auto execute) {
        const auto path=root/name;
        need(fs::create_directory(path),"new negative fixture directory");
        const auto handle=pin(path);
        raw::Take take;
        const auto id=mic.ready(take);
        const auto current=std::make_shared<std::atomic_bool>(true);
        need(bool(handle) && win::startInjected(take,id,path,mic.seen,{handle.get(),current}),"negative fixture not armed");
        execute(path,take,id,*current);
    };
    tryCase("stale-after-seal",[&](auto path,auto& take,auto id,auto& current){
        mic.seal(take,id,5);
        current=false;
        const auto refused=take.close(id,raw::Drain::closedAndDrained);
        need(refused && refused->writer.status==rec::TakeStatus::publishFailed && !refused->writer.frames &&
             entries(path)==0,"stale destination allowed publish or left ordinary staging");
    });
    tryCase("stale-before-write",[&](auto path,auto& take,auto id,auto& current){
        current=false;
        need(mic.send(take,id,0,2)==raw::Feed::queued,"rt feed was not unchanged");
        take.service(id);
        need(take.phase(id)==raw::Phase::writeFailed,"revoked sink wrote or swallowed dropped chunk");
        const auto refused=take.close(id,raw::Drain::closedAndDrained);
        need(refused && !refused->writer.frames && entries(path)==0,"write revoke left data");
    });
    tryCase("source-revoked-after-seal",[&](auto path,auto& take,auto id,auto&){
        mic.seal(take,id,4);
        take.revoke(id);
        const auto refused=take.close(id,raw::Drain::closedAndDrained);
        need(refused && refused->completion==raw::Phase::revoked &&
             refused->writer.status==rec::TakeStatus::cancelled && entries(path)==0,"revoked source published");
    });
    tryCase("no-next-packet",[&](auto path,auto& take,auto id,auto&){
        need(mic.send(take,id,0,2)==raw::Feed::queued && take.stop(id),"missing boundary case setup");
        const auto refused=take.close(id,raw::Drain::closedAndDrained);
        need(refused && refused->writer.status==rec::TakeStatus::cancelled &&
             entries(path)==0,"drain without a stop boundary published");
    });
    tryCase("collision-after-seal",[&](auto path,auto& take,auto id,auto&){
        mic.seal(take,id,5);
        {std::ofstream other(path/"raw.wav",std::ios::binary);other<<"old raw";other.close();need(bool(other),"write late collision marker");}
        const auto refused=take.close(id,raw::Drain::closedAndDrained);
        need(refused && refused->writer.status==rec::TakeStatus::destinationExists &&
             entries(path)==1 && read(path/"raw.wav")==bytes{'o','l','d',' ','r','a','w'},
             "collision clobbered old file or left ordinary staging");
    });
}
}
int main() try {
    Temp temp;
    parity(temp.root,44100,4); parity(temp.root,48000,5);
    verifyStereo(temp.root/"stereo");
    revokeAtAdmission(temp.root);
    negatives(temp.root);
    std::puts("PASS Windows staged RawTakeSink: exact mono PCM24 byte parity (44.1/48k, even/odd), existing stereo golden, Stop+drain only, revocation and late collision");
    return 0;
} catch(const std::exception& e) {std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
