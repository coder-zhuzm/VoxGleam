#include "core/rack/backing.hpp"
#include <array>
#include <cstdio>
#include <limits>
#include <stdexcept>

namespace {
void check(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
double rms(const std::vector<float>& x) {
    double sum=0;
    for(std::size_t i=128;i+128<x.size();++i)sum+=double(x[i])*x[i];
    return std::sqrt(sum/(x.size()-256));
}
}
int main() try {
    using namespace voxgleam::rack;
    const std::array<float,4> mono{.1f,.2f,.3f,.4f}, stereo{.5f,-.2f,-.3f,-.4f};
    auto song=prepareBacking(mono,stereo,48000,48000);
    check(song && std::equal(song->left.begin(),song->left.end(),mono.begin()),"equal-rate samples unmodified");
    auto centered=prepareBacking(mono,{},48000,48000);
    check(centered&&centered->right==centered->left,"mono maps to both channels");
    check(!prepareBacking(mono,{},32000,48000),"unsupported rate refused");
    std::stop_source quit;quit.request_stop();
    check(!prepareBacking(mono,stereo,48000,44100,quit.get_token()),"pre-cancel");
    BackingTransport t;
    std::array<float,8> l{},r{};
    check(t.attach(*song,48000)&&!t.playing(),"attach never starts");
    check(t.produce(l,r).produced==0&&l.back()==0,"idle silence");
    check(t.play()&&t.produce(l,r).produced==4&&!t.playing()&&l[4]==0&&r[0]==.5f,"defined EOF and stereo separation");
    check(!t.play()&&t.seek(1)&&t.range(1,3,true)&&t.play(),"explicit seek and looping");
    check(t.produce(l,r).produced==8&&l==std::array<float,8>{.2f,.3f,.2f,.3f,.2f,.3f,.2f,.3f},"exact loop without dropped/extra frame");
    t.pause();
    check(t.position()==1&&t.produce(l,r).produced==0&&r[7]==0.f,"pause preserves position");
    check(!t.produce({song->left.data(),song->left.size()},std::span(r).first(4)).ok&&song->left[0]==.1f,"no input/output alias mutation");
    check(!t.attach(*song,44100)&&!t.play(),"mismatched device rate disarms");
    for(auto src:{44100U,48000U}){
        const auto dst=src==44100?48000U:44100U;
        std::vector<float> tone(src/4),high(src/4),zeros(src/4);
        for (std::size_t i=0;i<tone.size();++i){
            tone[i]=.2f*std::sin(2*std::numbers::pi*1000*i/src);
            high[i]=.2f*std::sin(2*std::numbers::pi*23800*i/src);
        }
        const auto converted=prepareBacking(tone,zeros,src,dst);
        check(converted&&converted->left.size()==dst/4&&rms(converted->right)==0,"resample exact duration and no stereo bleed");
        check(std::abs(20*std::log10(rms(converted->left)/rms(tone)))<.08,"1 kHz passband preserved");
        if(src==48000){
            const auto rolled=prepareBacking(high,{},src,dst);
            check(rolled&&20*std::log10(rms(rolled->left)/rms(high)) < -20,"near-Nyquist downsampling attenuation");
        }
    }
    std::puts("PASS backing: play/pause/seek/loop/EOF, canonical stereo, 44.1/48 conversions, passband/stopband, cancellation and no alias");
    return 0;
} catch(const std::exception& e){std::fprintf(stderr,"%s\n",e.what());return 1;}
