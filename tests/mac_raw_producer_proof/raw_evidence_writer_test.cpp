#include "raw_evidence_writer.hpp"
#include <cstdlib>
#include <iostream>
#include <iterator>

namespace rec=voxgleam::recording;
namespace raw=rec::raw_input;
namespace proof=rec::raw_producer_proof;
namespace fs=std::filesystem;
constexpr char pending[]=".voxgleam-pending-fixture";
constexpr std::array<char,9> pcm{0,0,32,0,0,static_cast<char>(224),0,0,64};
constexpr proof::Stop stop{9,raw::Drain::closedAndDrained,raw::Phase::sealed,20,23,true,0};
void ck(bool v,unsigned line) { if (!v) {std::cerr<<"fail at "<<line<<'\n';std::exit(1);} }
#define CHECK(...) ck(static_cast<bool>((__VA_ARGS__)),__LINE__)
struct Fixture {
    Fixture(const fs::path& p):root(p) {
        CHECK(fs::create_directory(root) && ::chmod(root.c_str(),0700)==0);
        CHECK(::mkdir((root/pending).c_str(),0700)==0);
        parent.reset(::open(root.c_str(),O_RDONLY|O_CLOEXEC|O_DIRECTORY|O_NOFOLLOW));
        CHECK(parent);
    }
    auto begin(unsigned rate=48000) { return proof::Writer::begin(parent.get(),pending,"take",9,rate); }
    void compare(const proof::Evidence& evidence,unsigned rate) {
        struct stat reader{},final{};
        CHECK(::fstat(evidence.readonly.get(),&reader)==0 &&
              ::fstatat(evidence.directory.get(),"raw.wav",&final,AT_SYMLINK_NOFOLLOW)==0 &&
              proof::fd::sameWrittenFile(reader,final));
        CHECK((::fcntl(evidence.readonly.get(),F_GETFL)&O_ACCMODE)==O_RDONLY);
        CHECK(evidence.done.writer.frames==3 && evidence.done.writer.status==rec::TakeStatus::published &&
               evidence.done.lease==9 && evidence.rate==rate);
        // Known payload digest, computed independently from the file.
        rec::recovery::Sha256 hash; hash.update(pcm); CHECK(hash.digest()==evidence.pcmSha);
        const auto standard=root/"standard";
        rec::StemTake current(standard,{rate,20,{true,false,false,false},false});
        const std::array<float,3> x{.25f,-.25f,.5f};
        CHECK(current.push({20,x.size(),x,{},{},{}}));
        CHECK(current.finish(23).status==rec::TakeStatus::published);
        std::array<char,54> result{};
        CHECK(::pread(evidence.readonly.get(),result.data(),result.size(),0)==54);
        std::ifstream normal(standard/"raw.wav",std::ios::binary);
        const std::string expected(std::istreambuf_iterator<char>{normal},{});
        CHECK(expected==std::string(result.data(),result.size()));
    }
    fs::path root;
    proof::fd::Fd parent;
};
int main(int argc,char** argv) {
    CHECK(argc==2);
    const auto dir=fs::canonical(argv[1]);
    for (const unsigned rate:{44100u,48000u}) {
        Fixture a(dir/std::to_string(rate));
        auto w=a.begin(rate);
        CHECK(w && w->append({pcm.data(),3}) && w->append({pcm.data()+3,6}));
        auto e=w->publish(stop);
        CHECK(e && !fs::exists(a.root/pending) && !w->publish(stop));
        a.compare(*e,rate);
    }
    {
        Fixture a(dir/"bad-stop");
        auto w=a.begin(); CHECK(w && w->append(pcm));
        auto wrong=stop; wrong.drain=raw::Drain::unknown;
        CHECK(!w->publish(wrong) && !w->publish(stop) && !fs::exists(a.root/"take"));
    }
    {
        Fixture a(dir/"collision");
        auto w=a.begin(); CHECK(w && w->append(pcm));
        fs::create_directory(a.root/"take");
        std::ofstream(a.root/"take"/"keep")<<"keep";
        CHECK(!w->publish(stop) && fs::file_size(a.root/"take"/"keep")==4);
    }
    {
        Fixture a(dir/"rewire");
        auto w=a.begin(); CHECK(w && w->append(pcm));
        fs::rename(a.root/pending/"raw.wav",a.root/pending/"old.wav");
        fs::copy_file(a.root/pending/"old.wav",a.root/pending/"raw.wav");
        CHECK(!w->publish(stop) && !fs::exists(a.root/"take"));
    }
    {
        Fixture a(dir/"stage-swap");
        auto w=a.begin(); CHECK(w && w->append(pcm));
        fs::rename(a.root/pending,a.root/"other");
        fs::create_directory(a.root/pending);
        CHECK(!w->publish(stop) && !fs::exists(a.root/"take"));
    }
    {
        Fixture a(dir/"failed-write");
        auto w=a.begin(); CHECK(w && !w->append({pcm.data(),1}) && !w->append(pcm));
        CHECK(!w->publish(stop) && !fs::exists(a.root/"take"));
    }
    {
        Fixture a(dir/"existing-leaf");
        fs::create_symlink("/dev/null",a.root/pending/"raw.wav");
        CHECK(!a.begin() && fs::is_symlink(a.root/pending/"raw.wav"));
    }
    std::cout<<"8 writer provenance cases passed\n";
}
