#include "core/use_case/backing_wav.hpp"
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <random>
#include <type_traits>
#include <vector>

namespace take=voxgleam::app::backing_wav;
namespace app=voxgleam::app;
namespace fs=std::filesystem;

#if defined(__linux__) || (defined(__APPLE__) && defined(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES) && \
    defined(IOPOL_MATERIALIZE_DATALESS_FILES_OFF) && defined(SF_DATALESS))
namespace {
unsigned checks{};
void check(bool x,const char* why) {if(!x) throw std::runtime_error(why);++checks;}
constexpr take::Selection chosen{111,8,take::Role::backing,48000};
using Descriptor=app::suggestion_file::detail::Descriptor;
struct Scratch {
    fs::path path;
    Scratch() {
        const auto root=fs::canonical(fs::temp_directory_path());
        std::random_device random;
        for(unsigned i=0;i<8;++i) {
            auto candidate=root/("vg-pinned-backing-"+std::to_string(random()));
            if(fs::create_directory(candidate)) {path=std::move(candidate);return;}
        }
        throw std::runtime_error("isolation directory unavailable");
    }
    ~Scratch() { if(!path.empty()) {std::error_code e;fs::remove_all(path,e);} }
    [[nodiscard]] auto open(const char* leaf,take::Selection request=chosen,bool explicitPick=true) const {
        const Descriptor parent(::open(path.c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC));
        const Descriptor file(::openat(parent.get(),leaf,O_RDONLY|O_CLOEXEC|O_NOFOLLOW));
        check(parent && file,"fixture selected local descriptors");
        return take::SelectedFile::pin(request,explicitPick,parent.get(),file.get(),leaf);
    }
};

void pack(std::ostream& wav,std::int32_t x) { app::detail::integer(wav,static_cast<std::uint32_t>(x),3); }
void stereo(const fs::path& path,unsigned rate=48000) {
    std::ofstream f(path,std::ios::binary);
    const auto header=voxgleam::recording::pcm24::header(rate,2,18);
    f.write(header.data(),static_cast<std::streamsize>(header.size()));
    pack(f,1048576); pack(f,-4194304);
    pack(f,2097152); pack(f,6291456);
    pack(f,-1048576); pack(f,-2097152);
    f.close();check(bool(f),"fixture writes stereo RIFF");
}
void checkNo(const take::Result& result,take::Status status,const char* why) {
    check(result.status==status && !result.snapshot,why);
}
std::vector<char> bytes(const fs::path& p) {
    std::ifstream input(p,std::ios::binary);
    return {std::istreambuf_iterator<char>(input),{}};
}
void replaceSelected(const Scratch& d,const std::string& name) {
    const auto original=d.path/name;
    const auto identical=d.path/(name+".replacement");
    fs::copy_file(original,identical);
    fs::last_write_time(identical,fs::last_write_time(original));
    const auto held=d.path/(name+".held");
    fs::rename(original,held);
    fs::rename(identical,original);
    check(bytes(original)==bytes(held) && fs::last_write_time(original)==fs::last_write_time(held),
          "fixture changes only native inode despite identical bytes, name, size and timestamps used by legacy reader");
}
}

int main() try {
    static_assert(take::nativeSelectionSupported);
    static_assert(!std::is_copy_constructible_v<take::Snapshot>);
    Scratch d;
    stereo(d.path/"instrumental.WAV");
    auto source=d.open("instrumental.WAV");
    check(source && source->unchanged(),"keep independent read-only descriptor after chooser duplicates close");
    unsigned observations{};
    auto current=[&]{++observations;return chosen;};
    auto imported=source->load(chosen,current);
    check(imported.status==take::Status::loaded && imported.snapshot && observations==3 &&
          imported.snapshot->rate()==48000 && imported.snapshot->channels()==2 && imported.snapshot->frames()==3 &&
          imported.snapshot->identity().selection==chosen && imported.snapshot->identity().inode!=0 &&
          imported.snapshot->identity().fileBytes==62,"one observed chooser source with exact immutable identity");
    const auto bed=imported.snapshot->at(587);
    constexpr std::array<float,3> left{.125f,.25f,-.125f},right{-.5f,.75f,-.25f};
    check(bed.startFrame==587 && std::ranges::equal(bed.audio.left,left) &&
          std::ranges::equal(bed.audio.right,right),"actual exact stereo, no normalization or fold-down");
    auto baseline=app::detail::WavSource(d.path/"instrumental.WAV");
    check(std::ranges::equal(bed.audio.left,baseline.decode({0,3},{},0).samples) &&
          std::ranges::equal(bed.audio.right,baseline.decode({0,3},{},1).samples),"shared WAV parser unchanged for old path callers");
    const std::array<float,1> quiet{.125f};
    const auto merged=app::vocal_mix::render({{48000,quiet,quiet},586},bed);
    check(merged.status==app::vocal_mix::Status::ready && merged.startFrame==586 && merged.frames==4 &&
          merged.samplePeak==.75,"snapshot feeds existing pure aligned Mix without file reopen");

    auto wrongRole=chosen;wrongRole.role=take::Role::alreadyMixed;
    check(!d.open("instrumental.WAV",wrongRole) && !d.open("instrumental.WAV",chosen,false),
          "no role inference or implicit user selection");
    auto superseded=chosen;++superseded.chooserRevision;
    checkNo(source->load(chosen,[&]{return superseded;}),take::Status::stale,"stale exact chooser generation");
    checkNo(source->load(superseded,[&]{return superseded;}),take::Status::stale,"can't relabel a pinned file");
    std::stop_source cancel;cancel.request_stop();
    checkNo(source->load(chosen,current,cancel.get_token()),take::Status::cancelled,"cancellation has no snapshot");

    stereo(d.path/"rate.wav",44100);
    const auto mismatch=d.open("rate.wav");
    check(bool(mismatch),"chosen local other-rate fixture");
    checkNo(mismatch->load(chosen,current),take::Status::rateMismatch,"no implicit resampling");
    auto project44100=chosen;project44100.projectRate=44100;
    const auto sameRate=d.open("rate.wav",project44100);
    check(sameRate && sameRate->load(project44100,[&]{return project44100;}).snapshot,
          "44.1 kHz project can select same-rate WAV");
    app::detail::write_wav(d.path/"headroom.wav",48000,{1.25f,-.125f});
    const auto mono=d.open("headroom.wav");
    const auto unscaled=mono->load(chosen,current);
    check(unscaled.snapshot && unscaled.snapshot->channels()==1 &&
          unscaled.snapshot->at(0).audio.left.front()==1.25f && unscaled.snapshot->at(0).audio.right.empty(),
          "finite float mono remains raw; no clipping, boost or synthetic channel");
    check(app::vocal_mix::render({{48000,quiet,quiet},0},unscaled.snapshot->at(0)).status==app::vocal_mix::Status::wouldClip,
          "existing Mix peak guard, not importer normalization");
    app::detail::write_wav(d.path/"nan.wav",48000,{std::numeric_limits<float>::quiet_NaN()});
    const auto invalid=d.open("nan.wav");
    checkNo(invalid->load(chosen,current),take::Status::invalidWav,"shared decoder rejects nonfinite audio");
    {
        std::ofstream bad(d.path/"not-wave.wav",std::ios::binary);
        bad<<"unsupported file pretending to be a waveform, opaque fixture only\n";
    }
    const auto unsupported=d.open("not-wave.wav");
    checkNo(unsupported->load(chosen,current),take::Status::invalidWav,"mislabeled contents never accepted as audio");
    stereo(d.path/"truncated.wav");
    fs::resize_file(d.path/"truncated.wav",60);
    const auto truncated=d.open("truncated.wav");
    checkNo(truncated->load(chosen,current),take::Status::invalidWav,"do not emit partial WAV samples");

    {
        const auto large=d.path/"duration.wav";
        constexpr std::uint32_t data=(48000*app::maxSelectionSeconds+1)*6;
        std::ofstream headerOut(large,std::ios::binary);
        const auto header=voxgleam::recording::pcm24::header(48000,2,data);
        headerOut.write(header.data(),static_cast<std::streamsize>(header.size()));
        headerOut.close();
        fs::resize_file(large,header.size()+data); // sparse, no long fixture render
    }
    const auto longWav=d.open("duration.wav");
    checkNo(longWav->load(chosen,current),take::Status::tooLarge,"current 180 s arrangement limit before allocating samples");
    stereo(d.path/"huge.wav");
    fs::resize_file(d.path/"huge.wav",72ull*1024*1024+1);
    const auto huge=d.open("huge.wav");
    checkNo(huge->load(chosen,current),take::Status::tooLarge,"reject an oversized file before parsing bytes");

    // Swaps at preflight and after decoding both must fail, including when
    // copied contents/size/mtime match exactly. Ordinary WavSource's path
    // revision has no native identity and is deliberately not this authority.
    for(const unsigned checkpoint:{2u,3u}) {
        const auto name="swap-"+std::to_string(checkpoint)+".wav";
        stereo(d.path/name);
        const auto pinned=d.open(name.c_str());
        unsigned count{};
        checkNo(pinned->load(chosen,[&]{
            if(++count==checkpoint) replaceSelected(d,name);
            return chosen;
        }),take::Status::stale,"reject same-content inode substitution at either trust boundary");
        check(!pinned->unchanged(),"cannot silently consume the file replacing the chosen inode");
    }
    const Descriptor parent(::open(d.path.c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC));
    const Descriptor old(::openat(parent.get(),"swap-2.wav.held",O_RDONLY|O_CLOEXEC|O_NOFOLLOW));
    check(!take::SelectedFile::pin(chosen,true,parent.get(),old.get(),"swap-2.wav"),
          "stale file cannot bind to its replacement leaf");
    const auto edit=d.path/"instrumental.WAV";
    const auto mtime=fs::last_write_time(edit);
    // An in-place same-size edit restoring legacy mtime still changes ctime.
    {
        std::fstream f(edit,std::ios::in|std::ios::out|std::ios::binary);
        f.seekp(46);
        f.put(0x20);
    }
    fs::last_write_time(edit,mtime);
    checkNo(source->load(chosen,current),take::Status::stale,"same inode with updated native revision rejected");
    check(std::ranges::equal(imported.snapshot->at(587).audio.left,left),
          "earlier approved owned snapshot stays immutable after original pathname changes");
    fs::create_symlink("rate.wav",d.path/"alias.wav");
    const Descriptor real(::openat(parent.get(),"rate.wav",O_RDONLY|O_CLOEXEC|O_NOFOLLOW));
    check(!take::SelectedFile::pin(chosen,true,parent.get(),real.get(),"alias.wav"),"never substitute a symlink path");
    const Descriptor writable(::openat(parent.get(),"rate.wav",O_RDWR|O_CLOEXEC|O_NOFOLLOW));
    check(!take::SelectedFile::pin(chosen,true,parent.get(),writable.get(),"rate.wav"),"require read-only original handle");
    std::cout<<checks<<" pinned read-only backing WAV checks passed\n";
    return 0;
} catch(const std::exception& e) {
    std::cerr<<"FAIL "<<e.what()<<'\n';return 1;
}
#else
int main() {static_assert(!take::nativeSelectionSupported);std::cout<<"native backing intake unsupported on this platform\n";}
#endif
