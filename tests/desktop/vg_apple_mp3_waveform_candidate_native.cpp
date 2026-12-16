#include "apps/desktop/apple_mp3_waveform_candidate.hpp"
#include <iostream>
#include <string_view>
namespace vg=voxgleam::desktop::apple_mp3_candidate;
namespace dd=voxgleam::app::detail;
void expect(bool ok,const char* why) { if(!ok) throw std::runtime_error(why); }
template<class E,class F> void rejects(F f,const char* why) {
    try { f(); } catch(const E&) { std::cout<<"PASS rejected "<<why<<'\n'; return; }
    throw std::runtime_error(why);
}
int main(int n,char** a) {
    try {
        expect(n==2,"expected only the CI-created directory");
        const std::filesystem::path dir=a[1];
        const auto m=vg::read(dir/"mono-cbr.mp3");
        const auto s=vg::read(dir/"stereo-vbr.mp3");
        expect(m.info.sampleRate==44100 && m.info.totalFrames==24192 && m.info.channels==1,"mono duration/format");
        expect(s.info.sampleRate==48000 && s.info.totalFrames==25344 && s.info.channels==2,"stereo duration/format");
        unsigned distinct=0,monoTouched=0,stereoTouched=0;
        for (std::size_t i=0;i<m.left.size();++i) {
            const auto& ml=m.left[i]; const auto& mr=m.right[i]; const auto& sl=s.left[i]; const auto& sr=s.right[i];
            expect(ml.low==mr.low && ml.high==mr.high,"mono waveform did not mirror");
            monoTouched+=(ml.high-ml.low)>0.0001f;
            stereoTouched+=(sl.high-sl.low)>0.0001f;
            distinct+=(sl.low!=sr.low || sl.high!=sr.high);
        }
        expect(monoTouched>100 && stereoTouched>100 && distinct>100,"waveform bounds or lost stereo lanes");
        std::cout<<"PASS strict adapter: 24192 mono frames, 25344 stereo frames, bounded nonempty waveform and distinct stereo lanes\n";
        for (const auto name: {"wrong-magic.mp3","truncated.mp3","file-symlink.mp3","directory-symlink/mono-cbr.mp3"})
            rejects<dd::Invalid>([&]{(void)vg::read(dir/name);},name);
        std::stop_source stop;
        stop.request_stop();
        rejects<dd::Cancelled>([&]{(void)vg::read(dir/"mono-cbr.mp3",stop.get_token());},"pre-cancelled input");
        return 0;
    } catch (const std::exception& e) {
        std::cerr<<"FAIL "<<e.what()<<'\n'; return 1;
    }
}
