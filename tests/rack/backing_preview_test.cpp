#include "core/rack/backing_preview.hpp"
#include <fstream>
#include <iostream>
#include <random>

namespace fs=std::filesystem;
namespace rack=voxgleam::rack;
namespace wav=voxgleam::app::detail;
void require(bool condition,const char* why) {
    if(!condition) throw std::runtime_error(why);
}
struct Fixture {
    Fixture() {
        auto base=fs::temp_directory_path();
        std::random_device rd;
        do {path=base/("vox-backing-test-"+std::to_string(rd())+"-"+std::to_string(rd()));}
        while(!fs::create_directory(path));
    }
    ~Fixture() {
        std::error_code ec;
        for(auto name:{"stereo.wav","mono.wav","unsupported.wav","limit.wav","over.wav","not.wav","wrong.aiff"})
            fs::remove(path/name,ec);
        fs::remove(path,ec);
    }
    fs::path path;
};
void audio(const fs::path& file,unsigned rate,unsigned ch,std::uint32_t frames,bool sparse=false) {
    std::ofstream s(file,std::ios::binary);
    s.exceptions(std::ios::badbit|std::ios::failbit);
    const auto i=[&](auto n,auto width){wav::integer(s,static_cast<std::uint32_t>(n),width);};
    const auto bytes=frames*ch*2;
    s.write("RIFF",4); i(bytes+36,4); s.write("WAVEfmt ",8); i(16,4); i(1,2); i(ch,2);
    i(rate,4); i(rate*ch*2,4); i(ch*2,2); i(16,2); s.write("data",4); i(bytes,4);
    if(sparse) {s.seekp(static_cast<std::streamoff>(44ULL+bytes-1));s.put(0);return;}
    for(std::uint32_t j=0;j<frames;++j) {
        i((j%2)?24000:-24000,2);
        if(ch==2) i(j<frames/2 ? 0 : (j%2?8000:-8000),2);
    }
}
void rejects(const fs::path& f) {
    try {(void)rack::readBackingPreview(f);}
    catch(const wav::Invalid&) {return;}
    throw std::runtime_error("rejected input unexpectedly accepted");
}
int main() {
    Fixture t;
    const auto stereo=t.path/"stereo.wav", mono=t.path/"mono.wav";
    audio(stereo,44100,2,11025); audio(mono,48000,1,24000);
    const auto two=rack::readBackingPreview(stereo);
    require(two.info.sampleRate==44100 && two.info.totalFrames==11025 && two.info.channels==2,"stereo metadata");
    require(two.left.front().low<-.7f && two.left.front().high>.7f &&
            two.right.front().low==0.f && two.right.front().high==0.f,"independent initial channels");
    require(two.right.back().low<-.24f && two.right.back().high>.24f,"later right channel signal");
    const auto one=rack::readBackingPreview(mono);
    require(one.info.sampleRate==48000 && one.info.totalFrames==24000 && one.info.channels==1,"mono metadata");
    for(std::size_t i=0;i<one.left.size();++i)
        require(one.left[i].low==one.right[i].low && one.left[i].high==one.right[i].high,"mono staging copy");
    audio(t.path/"unsupported.wav",32000,1,4000); rejects(t.path/"unsupported.wav");
    audio(t.path/"wrong.aiff",48000,1,4000); rejects(t.path/"wrong.aiff");
    {std::ofstream bad(t.path/"not.wav");bad<<"not WAV";}
    rejects(t.path/"not.wav");
    audio(t.path/"limit.wav",48000,1,48000U*300,true);
    require(rack::readBackingPreview(t.path/"limit.wav").info.totalFrames==14400000,"exact five-minute bound");
    audio(t.path/"over.wav",48000,1,48000U*300+1,true); rejects(t.path/"over.wav");
    std::stop_source cancelled;
    cancelled.request_stop();
    bool noticed=false;
    try {(void)rack::readBackingPreview(stereo,cancelled.get_token());}
    catch(const wav::Cancelled&) {noticed=true;}
    require(noticed,"stop before import");
    std::cout<<"PASS mono/stereo envelopes, 44.1/48 metadata, 5:00 boundary, invalid data and stop\n";
}
