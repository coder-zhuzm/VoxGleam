#include "core/recording/native_raw_identity.hpp"
#include "core/recording/raw_input_take.hpp"
#include "core/use_case/pcm24_snapshot.hpp"
#include "../mac_completed_raw_handoff/sealed_raw_snapshot.hpp"
#include <cstdlib>
#include <iostream>
#include <iterator>

namespace rec=voxgleam::recording;
namespace raw=rec::raw_input;
namespace src=rec::native_raw_identity;
namespace fixture=rec::completed_raw_handoff;
namespace fs=std::filesystem;
using voxgleam::app::Pcm24Snapshot;
void ck(bool v,unsigned line) {if(!v){std::cerr<<"failure at "<<line<<'\n';std::exit(1);}}
#define CHECK(...) ck(static_cast<bool>((__VA_ARGS__)),__LINE__)

struct Case {
    explicit Case(const fs::path& parent,std::string name,unsigned rate=48000,bool native=true)
        : directory(parent/std::move(name)), choice{1,2,3,rate,1,0}, verified{choice,true,true,true} {
        hold.reset(::open(parent.c_str(),O_RDONLY|O_CLOEXEC|O_DIRECTORY|O_NOFOLLOW));
        CHECK(hold);
        lease=take.reserve(choice,verified,true);
        CHECK(lease && take.prepared(lease,verified));
        if(native) { writer=src::Writer::begin({hold.get(),true},directory,rate); CHECK(writer); }
        CHECK(take.start(lease,directory,verified,writer));
    }
    void block(std::span<const float> samples) {
        const std::array<rec::Samples,1> block{samples};
        CHECK(take.feed(lease,{1,2,frame,block,true,false})==raw::Feed::queued);
        frame+=samples.size();
        take.service(lease);
    }
    void seal() {
        CHECK(take.stop(lease));
        const std::array<float,1> none{};
        const std::array<rec::Samples,1> stop{none};
        CHECK(take.feed(lease,{1,2,frame,stop,true,false})==raw::Feed::stopBoundary);
    }
    auto done() {return take.close(lease,raw::Drain::closedAndDrained);}
    fs::path directory;
    raw::Choice choice;
    raw::Observation verified;
    raw::Take take;
    src::fd::Fd hold;
    std::shared_ptr<src::Writer> writer;
    raw::Id lease{};
    std::uint64_t frame{100};
};

std::string bytes(const fs::path& p) {
    std::ifstream f(p,std::ios::binary);
    return {std::istreambuf_iterator<char>{f},{}};
}
int main(int argc,char** argv) {
    CHECK(argc==2);
    const auto root=fs::canonical(argv[1]);
    CHECK(fs::is_empty(root) && ::chmod(root.c_str(),0700)==0);
    constexpr std::array<float,3> signal{.25f,-1.f,2.f};
    for(unsigned rate:{44100u,48000u}) {
        Case a(root,"new-"+std::to_string(rate),rate);
        a.block(signal);
        CHECK(!a.writer->takeEvidence());
        a.seal();
        CHECK(!a.take.close(a.lease,raw::Drain::unknown) && !a.writer->takeEvidence());
        const auto done=a.done();
        CHECK(done && done->lease==a.lease && done->completion==raw::Phase::sealed &&
              done->writer.status==rec::TakeStatus::published && done->writer.frames==3 &&
              done->writer.clippedSamples[0]==1 && done->firstFrame==100 && done->endFrame==103);
        auto receipt=a.writer->takeEvidence();
        CHECK(receipt && receipt->frames==3 && receipt->rate==rate &&
              (fcntl(receipt->readonly.get(),F_GETFL)&O_ACCMODE)==O_RDONLY &&
              !a.writer->takeEvidence());
        const fixture::Scope scope{1,2,a.lease,3};
        auto seal=fixture::Seal::pin(scope,raw::Drain::closedAndDrained,*done,receipt->rate,receipt->pcmSha,
                                     receipt->directory.get(),receipt->readonly.get());
        CHECK(seal);
        auto snapshot=seal->snapshot(true,[&]{return fixture::Current{scope,true,true};});
        CHECK(snapshot);
        const auto packed=snapshot->wavBytes();
        Pcm24Snapshot::Builder parser(packed.size());
        parser.append({reinterpret_cast<const unsigned char*>(packed.data()),packed.size()});
        const auto source=std::move(parser).seal();
        CHECK(source && source->revision().totalFrames==3 &&
              source->decode({0,3}).samples==std::vector<float>{.25f,-1.f,8388607.f/8388608.f});
        Case plain(root,"ordinary-"+std::to_string(rate),rate,false);
        plain.block(signal); plain.seal();
        CHECK(plain.done()->writer.status==rec::TakeStatus::published);
        CHECK(bytes(plain.directory/"raw.wav")==bytes(a.directory/"raw.wav"));
    }
    {
        Case a(root,"abort");
        a.block(signal); a.seal(); a.take.revoke(a.lease);
        CHECK(a.done()->writer.status==rec::TakeStatus::cancelled &&
              !fs::exists(a.directory) && !a.writer->takeEvidence());
        for(const auto& child:fs::directory_iterator(root))
            CHECK(!child.path().filename().string().starts_with(".voxgleam-pending-"));
    }
    {
        Case a(root,"swapped");
        a.block(signal); a.seal();
        const auto done=a.done();
        CHECK(done && done->writer.status==rec::TakeStatus::published);
        fs::rename(a.directory/"raw.wav",a.directory/"original.wav");
        fs::copy_file(a.directory/"original.wav",a.directory/"raw.wav");
        CHECK(!a.writer->takeEvidence());
    }
    {
        Case a(root,"existing");
        a.block(signal); a.seal();
        CHECK(fs::create_directory(a.directory));
        std::ofstream(a.directory/"keep.txt")<<"keep";
        CHECK(a.done()->writer.status==rec::TakeStatus::destinationExists &&
              bytes(a.directory/"keep.txt")=="keep" && !a.writer->takeEvidence());
    }
    {
        Case a(root,"long");
        constexpr std::size_t block=rec::StemTake::maxFrames;
        const std::array<float,block> quiet{};
        constexpr std::uint64_t frames=48000ull*voxgleam::app::maxSelectionSeconds+1;
        for(std::uint64_t written=0;written<frames;) {
            const auto n=static_cast<std::size_t>(std::min<std::uint64_t>(block,frames-written));
            a.block(std::span(quiet).first(n));
            written+=n;
        }
        a.seal();
        const auto done=a.done();
        CHECK(done && done->writer.status==rec::TakeStatus::published && done->writer.frames==frames &&
              fs::file_size(a.directory/"raw.wav")==44+3*frames+1 && !a.writer->takeEvidence());
    }
    std::cout<<"6 production producer / raw-input STM synthetic cases passed\n";
}
