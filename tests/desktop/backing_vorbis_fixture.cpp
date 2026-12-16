#include "apps/desktop/backing_codec_preview.hpp"

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace vg=voxgleam::desktop;
namespace rack=voxgleam::rack;
namespace fs=std::filesystem;
namespace detail=voxgleam::app::detail;

void require(bool test,const char* message) {
    if (!test) throw std::runtime_error(message);
}
template<class A>
void rejects(A&& action,const char* reason=nullptr) {
    try { action(); }
    catch (const detail::Invalid& e) {
        require(!reason || std::string_view(e.what())==reason,"wrong rejection stage");
        return;
    }
    throw std::runtime_error("unexpected preview acceptance");
}

#if defined(VOXGLEAM_ENABLE_VORBIS_BACKING_PREVIEW) && VOXGLEAM_ENABLE_VORBIS_BACKING_PREVIEW
void valid(const fs::path& source,unsigned rate,unsigned channels) {
    const auto preview=vg::readDesktopBackingPreview(source);
    require(preview.info.sampleRate==rate && preview.info.channels==channels && preview.info.bits==32 &&
            preview.info.format==vg::vorbis_preview_detail::formatTag && preview.info.totalFrames==rate/5,
            "wrong synthetic Vorbis source metadata");
    int usedLeft=0,usedRight=0,distinct=0;
    for (std::size_t i=0;i<rack::backingPreviewBins;++i) {
        const auto& left=preview.left[i]; const auto& right=preview.right[i];
        usedLeft+=left.low<-.005f || left.high>.005f;
        usedRight+=right.low<-.005f || right.high>.005f;
        distinct+=std::abs(left.low-right.low)>.005f || std::abs(left.high-right.high)>.005f;
    }
    require(usedLeft>550 && usedRight>550 && (channels==2 ? distinct>300 : distinct==0),
            "missing PCM energy, stereo independence or mono copy");
    rejects([&] { (void)rack::readBackingPreview(source); }); // WAV-only reader never grants playback
    std::cout<<"PASS true Vorbis "<<rate<<" Hz / "<<channels<<"ch / "<<preview.info.totalFrames
             <<" frames; "<<usedLeft<<"/"<<usedRight<<" signal bins, "<<distinct<<" distinct\n";
}
#endif

int run(const fs::path& dir) {
    const auto pick=vg::backingPickerPattern();
    require(!pick.contains("*.mp3"),"MP3 must remain unadvertised");
#if defined(VOXGLEAM_ENABLE_VORBIS_BACKING_PREVIEW) && VOXGLEAM_ENABLE_VORBIS_BACKING_PREVIEW
    require(pick.contains("*.ogg"),"opted in but picker did not advertise Ogg");
    valid(dir/"stereo.ogg",48000,2);
    valid(dir/"mono.OGG",44100,1);
    for (const auto* name:{"opus.ogg","renamed-wave.ogg","corrupt.ogg","bad-packet.ogg","truncated.ogg",
         "trailing.ogg","chain.ogg","bad-rate.ogg","bad-channels.ogg","beyond-limit.ogg","known.mp3"}) {
        const auto reason=std::string_view(name)=="bad-packet.ogg"?"Vorbis audio packet decode failed":nullptr;
        rejects([&] { (void)vg::readDesktopBackingPreview(dir/name); },reason);
        std::cout<<"PASS reject "<<name<<'\n';
    }
#else
    require(!pick.contains("*.ogg"),"default-off picker advertised Ogg");
    rejects([&] { (void)vg::readDesktopBackingPreview(dir/"stereo.ogg"); });
    std::cout<<"PASS default-disabled Ogg and MP3 remain unadvertised\n";
#endif
    std::stop_source cancelled;
    cancelled.request_stop();
    try {
        (void)vg::readDesktopBackingPreview(dir/"stereo.ogg",cancelled.get_token());
        throw std::runtime_error("a cancelled preview returned a waveform");
    } catch (const detail::Cancelled&) {
        std::cout<<"PASS pre-cancelled preview stopped before decode\n";
    }
    const auto wav=vg::readDesktopBackingPreview(dir/"known.wav");
    const auto aiff=vg::readDesktopBackingPreview(dir/"known.aiff");
    require(wav.info.totalFrames==4410 && aiff.info.totalFrames==4410,
            "existing WAV/AIFF source regression");
    std::cout<<"PASS existing WAV/AIFF remain readable\n";
    return 0;
}
#ifdef _WIN32
int wmain(int argc,wchar_t** argv) try {
#else
int main(int argc,char** argv) try {
#endif
    require(argc==2,"provide only the local synthetic fixture directory");
    return run(fs::canonical(argv[1]));
} catch(const std::exception& e) {
    std::cerr<<"FAIL "<<e.what()<<'\n';
    return 1;
}
