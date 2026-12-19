// Integration only after adding the corresponding long_wet_archive.hpp.
// Deliberately test the real native writer, archive, chooser-FD pin and worker,
// with synthetic input samples and a UI-thread-only test transport.
#define VOXGLEAM_BUILD_LONG_WET_WORKER_CONTRACT 1
#include "apps/desktop/mac_long_wet_export_worker.hpp"
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <thread>
namespace j=desktop::long_wet_export;
namespace r=voxgleam::recording;
namespace fs=std::filesystem;
namespace raw=r::raw_input;
using J=j::NativeWorker;using S=j::native::LongWetStatus;
struct Grant final:r::mac_capture::Bridge::TransportLease {
    const std::thread::id owner=std::this_thread::get_id();
    bool current() const noexcept override {if(owner!=std::this_thread::get_id())std::abort();return true;}
};
unsigned n{};
void check(bool good,const char* what){++n;if(!good){std::cerr<<"failed: "<<what<<'\n';std::exit(1);}}
std::string fingerprint(const fs::path& p) {
 std::ifstream f(p,std::ios::binary);if(!f)throw std::runtime_error("unable to read verified output");
 r::recovery::Sha256 hash;std::array<char,65536> chunk;
 while(f.read(chunk.data(),chunk.size()) || f.gcount()>0)
     hash.update(std::span<const char>{chunk.data(),static_cast<std::size_t>(f.gcount())});
 if(!f.eof())throw std::runtime_error("short fixture read");
 return hash.digest();
}
struct Temp {
    std::string str=(fs::canonical(fs::temp_directory_path())/"vg-native-worker62-XXXXXX").string();
    Temp(){check(::mkdtemp(str.data())!=nullptr,"temp");}
    ~Temp(){std::error_code ec;fs::remove_all(str,ec);}
};
int main(int argc,char** argv){
 const bool longRun=argc==2 && std::string_view(argv[1])=="--long";
 const auto frames=longRun?48000u*180u+1u:7u;
 Temp tmp;const fs::path base=tmp.str,dest=base/"take";auto folder=j::Folder::pin(base,2,true);
 check(bool(folder),"private folder");
 raw::Take take;raw::Choice selected{11,12,13,48000,1,0};
 raw::Observation exact{selected,true,true,true};
 const auto id=take.reserve(selected,exact,true);check(id && take.prepared(id,exact),"exact synthetic capture setup");
 auto writer=j::native::Writer::begin({*folder->borrow(base,2),true},dest,48000);check(bool(writer),"real writer");
 auto archive=j::native::LongWetArchive::bind(writer,id);check(bool(archive),"bind before start");
 int ctx{};
 raw::PrintedVocalProcessor proc{48000,0,&ctx,[](void*,r::Samples in,std::span<float> l,std::span<float> b) noexcept {
     for(size_t i=0;i<in.size();++i){l[i]=in[i]/2.f;b[i]=-in[i];}return true;
 }};
 check(take.startPrinted(id,dest,exact,proc,writer),"begin same writer");
 std::array<float,2048> sample{};
 for(unsigned pos=0;pos<frames;) {
    const auto count=std::min<unsigned>(sample.size(),frames-pos);
    for(unsigned i=0;i<count;i++)sample[i]=float(int((pos+i)%17)-8)/16.f;
    const std::array<r::Samples,1> lanes{r::Samples(sample).first(count)};
    if(take.feed(id,{11,12,7400u+pos,lanes,true,false})!=raw::Feed::queued) {std::cerr<<"feed\n";return 1;}
    take.service(id);pos+=count;
 }
 const std::array<r::Samples,1> final{r::Samples(sample).first(1)};
 check(take.stop(id) && take.feed(id,{11,12,7400u+frames,final,true,false})==raw::Feed::stopBoundary,"positive stop");take.service(id);
 auto receipt=take.close(id,raw::Drain::closedAndDrained);
 check(receipt && archive->seal(*receipt),"archive sealed after real drain");
 check(bool(writer->takeEvidence(*receipt))==!longRun,"short review kept; oversize does not acquire in-memory evidence");writer.reset();
 const auto dry=fingerprint(dest/"raw.wav"),wet=fingerprint(dest/"wet.wav");
 check(fs::file_size(dest/"raw.wav")==44+frames*3u+(frames%2u) && fs::file_size(dest/"wet.wav")==44+frames*6u,"paired PCM sizes");
 J::Source src{{11,51,id,880},std::make_shared<const j::native::LongWetArchive>(std::move(*archive))};
 auto once=[&](const fs::path& out,S expected) {
     auto f=j::Folder::pin(base,202,true);check(bool(f),"chosen private output parent");
     auto held=std::make_shared<Grant>();auto job=J::begin(src,src,202,202,std::move(*f),out,true,held);
     check(bool(job),"start desktop job");auto limit=std::chrono::steady_clock::now()+std::chrono::seconds(10);
     while(!job->done() && std::chrono::steady_clock::now()<limit)std::this_thread::yield();
     check(job->result()==expected,"verified worker status");job.reset();
 };
 const auto output=base/"wet-export.wav";
 once(output,S::saved);check(fingerprint(output)==wet,"true PCM24 stereo export");
 once(output,S::exists);check(fingerprint(output)==wet,"no replacement on collision");
 check(fingerprint(dest/"raw.wav")==dry && fingerprint(dest/"wet.wav")==wet,"originals unchanged");
 for(auto& e:fs::directory_iterator(base))check(e.path()==output || e.path()==dest,"no stray staged file");
 std::cout<<frames<<" frames; "<<n<<" joined native archive / desktop worker checks passed\n";
}
