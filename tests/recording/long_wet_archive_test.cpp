// Standalone, no devices: c++ -std=c++20 -O2 -I. tests/recording/long_wet_archive_test.cpp -o /tmp/vg-long && /tmp/vg-long
#include "core/recording/long_wet_archive.hpp"
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace vg=voxgleam::recording;
namespace arch=vg::native_printed_vocal_destination;
namespace raw=vg::raw_input;
namespace fs=std::filesystem;
using S=arch::LongWetStatus;

static unsigned assertions{};
void check(bool pass, const char* what) {
    ++assertions;
    if(!pass) throw std::runtime_error(what);
}
struct FixtureDir {
    fs::path path;
    arch::fd::Fd fd;
    FixtureDir() {
        auto s=(fs::canonical(fs::temp_directory_path())/"vg-long-wet-XXXXXX").string();
        if(!::mkdtemp(s.data())) throw std::runtime_error("mkdtemp");
        path=s;
        fd.reset(::open(path.c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW));
        check(bool(fd),"open private fixture directory");
    }
    ~FixtureDir() {std::error_code ec;fs::remove_all(path,ec);}
};
bool print(void*,vg::Samples input,std::span<float> a,std::span<float> b) noexcept {
    for(std::size_t j=0;j<input.size();++j) { a[j]=input[j]*.5f; b[j]=-input[j]*.25f;}
    return true;
}
int decode(const unsigned char* p) {
    int n=p[0]|(int(p[1])<<8)|(int(p[2])<<16);
    return n>=8388608?n-16777216:n;
}
void probe(const fs::path& path,std::uint64_t total,unsigned rate) {
    // Independent canonical PCM oracle at each side of the old boundary,
    // the end, and across internal block boundaries. No full WAV allocation.
    std::ifstream f(path,std::ios::binary);
    std::array<unsigned char,44> h{};
    f.read(reinterpret_cast<char*>(h.data()),44);
    const auto le=[&](unsigned i){return std::uint32_t(h[i])|(std::uint32_t(h[i+1])<<8)|
        (std::uint32_t(h[i+2])<<16)|(std::uint32_t(h[i+3])<<24);};
    check(f.good() && !std::memcmp(h.data(),"RIFF",4) && !std::memcmp(h.data()+8,"WAVEfmt ",8) &&
          !std::memcmp(h.data()+36,"data",4) && le(4)==36+6*total && le(40)==6*total &&
          le(24)==rate && h[22]==2 && h[34]==24 && fs::file_size(path)==44+6*total,"exact RIFF dimensions");
    const std::array<std::uint64_t,8> points{0,1,10921,10922,10923,std::uint64_t(rate)*180-1,
                                             std::uint64_t(rate)*180,total-1};
    for(auto n:points) if(n<total) {
        f.seekg(static_cast<std::streamoff>(44+6*n));
        std::array<unsigned char,6> p{};
        f.read(reinterpret_cast<char*>(p.data()),6);
        const int step=int(n%65)-32;
        check(f.good() && decode(p.data())==step*32768 && decode(p.data()+3)==-step*16384,
              "exact signed stereo frame");
    }
}
void run(unsigned rate,std::uint64_t total,bool fullNegatives) {
    FixtureDir src,dest,unrelated;
    const auto takePath=src.path/"take";
    raw::Take t;
    const raw::Choice choice{11,3,2,rate,1,0};
    const raw::Observation fresh{choice,true,true,true};
    auto lease=t.reserve(choice,fresh,true);
    check(lease && t.prepared(lease,fresh),"fresh selected input");
    auto writer=arch::Writer::begin({src.fd.get(),true},takePath,rate);
    check(bool(writer),"real pair writer");
    check(!arch::LongWetArchive::bind({},lease) && !arch::LongWetArchive::bind(writer,0),"invalid binding");
    auto archive=arch::LongWetArchive::bind(writer,lease);
    auto wrong=arch::LongWetArchive::bind(writer,lease+1);
    check(archive && wrong && !archive->frames(),"bind before capture");
    int context{};
    check(t.startPrinted(lease,takePath,fresh,{rate,0u,&context,&print},writer),"start same writer");
    std::array<float,2048> samples{};
    constexpr std::uint64_t clockBase=112;
    for(std::uint64_t i=0;i<total;) {
        const auto cnt=static_cast<unsigned>(std::min<std::uint64_t>(samples.size(),total-i));
        for(unsigned j=0;j<cnt;++j) samples[j]=float(int((i+j)%65)-32)/128.f;
        const std::array<vg::Samples,1> capture{vg::Samples(samples.data(),cnt)};
        if(t.feed(lease,{choice.input,choice.incarnation,clockBase+i,capture,true,false})!=raw::Feed::queued)
            throw std::runtime_error("synthetic capture feed");
        t.service(lease); i+=cnt;
    }
    const std::array<vg::Samples,1> next{vg::Samples(samples.data(),1)};
    check(t.stop(lease) && t.feed(lease,{choice.input,choice.incarnation,clockBase+total,next,true,false})==
          raw::Feed::stopBoundary,"true stop boundary");
    check(!t.close(lease,raw::Drain::unknown),"uncertain close rejected");
    auto done=t.close(lease,raw::Drain::closedAndDrained);
    check(done && done->writer.frames==total,"actual closed recording");
    check(!wrong->seal(*done) && !wrong->frames(),"wrong lease rejected");
    check(archive->seal(*done) && archive->frames()==total && archive->rate()==rate,"long capability sealed");
    check(!archive->seal(*done),"no duplicate seal");
    auto existing=writer->takeEvidence(*done);
    check(bool(existing)==(total<=std::uint64_t(rate)*180),"ordinary bounded evidence cap unchanged");
    check(!arch::LongWetArchive::bind(writer,lease),"late writer injection rejected");
    const auto out=dest.path/"my-stereo.wav";
    const arch::LongWetDestination chosen{8,dest.fd.get(),out,true};
    const auto freshIntent=[] {return true;};
    check(archive->save(chosen,freshIntent)==S::saved,"save full Wet");
    probe(out,total,rate);
    check(archive->save(chosen,freshIntent)==S::exists,"existing Wet untouched");
    if(!fullNegatives) return;
    auto d=chosen;
    d.path=dest.path/"absent.wav";
    check(archive->save(d,[]{return false;})==S::stale && !fs::exists(d.path),"stale before stage");
    auto refuse=d;refuse.explicitlyChosen=false;
    check(archive->save(refuse,freshIntent)==S::cancelled,"explicit export required");
    auto gen=d;gen.revision=0;
    check(archive->save(gen,freshIntent)==S::invalidDestination,"chooser revision required");
    auto other=d;other.directory=unrelated.fd.get();
    check(archive->save(other,freshIntent)==S::invalidDestination,"folder/path mismatch");
    std::stop_source stop;
    check(archive->save(d,[&]{stop.request_stop();return true;},stop.get_token())==S::cancelled &&
          !fs::exists(d.path),"cancel before write");
    auto ext=d;ext.path.replace_extension(".mp3");
    check(archive->save(ext,freshIntent)==S::invalidDestination,"non-WAV rejected");
    check(archive->saveGuarded(d,freshIntent,[](auto&){return S::saved;})==S::stale &&
          !fs::exists(d.path),"guard cannot invent successful rename");
    check(archive->saveGuarded(d,freshIntent,[](auto&){return S::stale;})==S::stale &&
          !fs::exists(d.path),"retirement between staging and commit");
    check(archive->saveGuarded(d,freshIntent,[&](auto& publish){
        std::ofstream(d.path)<<"pre-existing"; return publish();
    })==S::exists && fs::file_size(d.path)==12,"late collision not replaced");
    unsigned entries=0;
    for(const auto& e:fs::directory_iterator(dest.path)) { (void)e;++entries; }
    check(entries==2,"all owned stages removed");
    // Semantically identical replacement bytes do not restore writer authority.
    auto rawPath=takePath/"raw.wav",old=src.path/"writer-owned-raw";
    fs::rename(rawPath,old);fs::copy_file(old,rawPath);
    d.path=dest.path/"should-not-exist.wav";
    check(archive->save(d,freshIntent)==S::sourceChanged && !fs::exists(d.path),"replaced dry partner refused");
}
int main(int argc,char** argv) {
    try {
        run(44100,16387,true);
        if(argc<2 || std::string_view(argv[1])!="--quick") {
            run(44100,180ull*44100,false);              // still bounded-review eligible
            run(48000,180ull*48000+1,false);            // first frame past old limit, odd RAW pad
            run(44100,241ull*44100+37,false);           // full song, final partial read
        }
        std::cout<<assertions<<" fixed checks passed; actual synthetic capture/stop/pair writer/stream save\n";
    } catch(const std::exception& e) {std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
}
