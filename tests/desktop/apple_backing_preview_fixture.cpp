// Synthetic signals only. The optional positive pair must be encoded on the
// approved Apple SDK machine, never from user media. See main's arguments.
#include "apps/desktop/apple_backing_preview.hpp"
#include <iostream>
#include <random>

namespace fs=std::filesystem;
namespace ds=voxgleam::desktop;
namespace wav=voxgleam::app::detail;

void verify(bool condition,const char* label) {
    if(!condition) throw std::runtime_error(label);
}

struct Temporary {
    fs::path dir;
    Temporary() {
        const auto base=fs::canonical(fs::temp_directory_path());
        std::random_device random;
        do { dir=base/("vox-aac-fixture-"+std::to_string(random())+"-"+std::to_string(random())); }
        while(!fs::create_directory(dir));
    }
    ~Temporary() {
        std::error_code error;
        for(auto name:{"bad.aac","reference.m4a","no-link.aac"})
            fs::remove(dir/name,error);
        fs::remove(dir,error);
    }
};

void write(const fs::path& path,std::string_view data) {
    std::ofstream file(path,std::ios::binary);
    file.exceptions(std::ios::badbit|std::ios::failbit);
    file.write(data.data(),static_cast<std::streamsize>(data.size()));
}

std::string be32(unsigned n) {
    return {static_cast<char>(n>>24),static_cast<char>(n>>16),static_cast<char>(n>>8),static_cast<char>(n)};
}
std::string box(std::string_view type,const std::string& data) {
    return be32(static_cast<unsigned>(8+data.size()))+std::string(type)+data;
}
std::string referenceM4a() {
    // AAC-shaped container but an external dref (version=0, flags=0). No AAC data.
    const auto dref=box("dref",be32(0)+be32(1)+box("url ",be32(0)));
    const auto media=box("minf",box("dinf",dref));
    return box("ftyp","M4A "+be32(0)+std::string("M4A "))+box("mdat","x")
           +box("moov",box("trak",box("mdia",media)));
}

void rejects(const fs::path& path,std::string_view expected={}) {
    try { (void)ds::readAppleAacPreview(path); }
    catch (const wav::Invalid& error) {
        verify(expected.empty() || std::string_view(error.what()).find(expected)!=std::string_view::npos,
               "unexpected negative fixture failure");
        return;
    }
    throw std::runtime_error("negative AAC fixture was accepted");
}

void seed(const fs::path& parent) {
    // Writes only into a newly made fixture directory. No existing output can be replaced.
    verify(fs::create_directory(parent),"fixture directory must be new");
    std::ofstream out(parent/"synthetic-mono.wav",std::ios::binary);
    out.exceptions(std::ios::failbit|std::ios::badbit);
    constexpr unsigned frames=24000, rate=48000;
    const auto i=[&](unsigned value,unsigned width){ wav::integer(out,value,width); };
    out.write("RIFF",4); i(36+2*frames,4); out.write("WAVEfmt ",8); i(16,4);
    i(1,2); i(1,2); i(rate,4); i(rate*2,4); i(2,2); i(16,2);
    out.write("data",4); i(2*frames,4);
    for(unsigned index=0;index<frames;++index) {
        const auto sample=9000.0*std::sin(6.283185307179586*997.0*index/rate);
        i(static_cast<std::uint16_t>(static_cast<std::int16_t>(sample)),2);
    }
}
void positive(const fs::path& path) {
    const auto before=fs::last_write_time(path);
    const auto bytes=fs::file_size(path);
    const auto preview=ds::readAppleAacPreview(path);
    verify(preview.info.sampleRate==48000 && preview.info.channels==1
           && preview.info.totalFrames>=20000 && preview.info.totalFrames<=27000,
           "AAC seed metadata");
    bool signal=false;
    for(std::size_t i=0;i<preview.left.size();++i) {
        const auto left=preview.left[i], right=preview.right[i];
        verify(left.low==right.low && left.high==right.high,"mono preview duplication");
        signal|=left.high>.1f && left.low<-.1f;
    }
    verify(signal,"AAC synthetic waveform absent");
    verify(bytes==fs::file_size(path) && before==fs::last_write_time(path),"modified input");
}

int main(int argc,char** argv) {
    if(argc==3 && std::string_view(argv[1])=="--seed-wav") {
        seed(argv[2]);
        return 0;
    }
    verify(argc==1 || argc==3,"pass both synthetic .m4a and .aac ADTS files, or neither");
    Temporary tmp;
    write(tmp.dir/"bad.aac","bad ADTS header bytes");
    write(tmp.dir/"reference.m4a",referenceM4a());
    if(!ds::appleAacPreviewAvailable) {
        verify(argc==1,"native AAC fixture requires the opt-in Apple Silicon SDK build");
        rejects(tmp.dir/"bad.aac","unavailable");
        return 0;
    }
    rejects(tmp.dir/"bad.aac","ADTS");
    rejects(tmp.dir/"reference.m4a","self-contained");
    fs::create_symlink(tmp.dir/"bad.aac",tmp.dir/"no-link.aac");
    rejects(tmp.dir/"no-link.aac","path");
    rejects("relative.aac","regular local");
    std::stop_source cancelled;
    cancelled.request_stop();
    bool stopped=false;
    try { (void)ds::readAppleAacPreview(tmp.dir/"bad.aac",cancelled.get_token()); }
    catch(const wav::Cancelled&) { stopped=true; }
    verify(stopped,"AAC cancellation did not short-circuit");
    if(argc==3) {
        positive(argv[1]);
        positive(argv[2]);
        std::cout<<"native synthetic M4A and ADTS previews verified\n";
    } else {
        std::cout<<"AAC negative fixtures only; no native positive input supplied\n";
    }
}
