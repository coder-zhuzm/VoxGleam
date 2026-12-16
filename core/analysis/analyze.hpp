#pragma once
#include "../use_case/types.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <numbers>
#include <numeric>
#include <sstream>
#include <string>
#include <vector>
namespace voxgleam::analysis {
constexpr double pi = std::numbers::pi;
inline double db(double x) { return 20*std::log10(std::max(1.e-8,x)); }
inline double powerDb(double x) { return db(std::sqrt(std::max(0.,x))); }
inline double quantile(std::vector<double> a,double q) {
    if(a.empty()) return -160;
    auto pos=a.begin()+static_cast<std::ptrdiff_t>((a.size()-1)*q);
    std::nth_element(a.begin(),pos,a.end()); return *pos;
}
// An equality fingerprint over decoded mono samples and format, not a security primitive.
inline std::string fingerprint(const std::vector<float>& x,unsigned rate,unsigned bits,unsigned format) {
    uint64_t h=14695981039346656037ULL;
    auto put=[&](uint32_t w) {
        for(int i=0;i<4;++i) { h ^= (w>>(8*i))&255; h *= 1099511628211ULL; }
    };
    put(rate); put(bits); put(format);
    for(float v:x) put(std::bit_cast<uint32_t>(v));
    std::ostringstream s;
    s << std::hex << std::setw(16) << std::setfill('0') << h;
    return s.str();
}
struct Event { double startSec, endSec; std::string tag; };
struct Result {
    double activeSec{}, voicedSec{}, levelMedian{-160}, levelSpread{}, samplePeak{}, roomDb{-160};
    double medianF0{}, medianPresence{-160}, lowRatio{-160};
    bool roomKnown{}, sustained{}, severe{}, usable{};
    int sibilants{}, rumbleFrames{}, lowPresenceFrames{};
    std::vector<Event> events;
    std::vector<std::string> warnings;
};
struct LowPass {
    double b0,b1,b2,a1,a2,z1=0,z2=0;
    LowPass(double rate,double frequency) {
        const double w=2*pi*frequency/rate, c=std::cos(w), a=std::sin(w)/std::sqrt(2.), n=1+a;
        b0=.5*(1-c)/n; b1=2*b0; b2=b0; a1=-2*c/n; a2=(1-a)/n;
    }
    double tick(double x) {
        const double y=x*b0+z1; z1=x*b1-y*a1+z2; z2=x*b2-y*a2; return y;
    }
};
struct Pitch { double hz{}, confidence{}; };
// Normalized autocorrelation on an anti-aliased low-rate waveform. Select the earliest
// strong local peak close to the global maximum to avoid octave-down errors.
inline Pitch periodicity(const std::vector<double>& x, unsigned rate) {
    int n=static_cast<int>(x.size());
    int lo=static_cast<int>(rate/1050.), hi=std::min(n/2,static_cast<int>(rate/70.));
    if(lo<2 || hi<=lo+2) return {};
    const double mu=std::accumulate(x.begin(),x.end(),0.)/n;
    std::vector<double> corr(hi+2,0);
    double top=0.;
    for(int k=lo-1;k<=hi+1;++k) {
        double ab=0,aa=0,bb=0;
        for(int j=k;j<n;++j) {
            double a=x[j]-mu, b=x[j-k]-mu;
            ab+=a*b; aa+=a*a; bb+=b*b;
        }
        corr[k]=ab/std::sqrt(std::max(1.e-24,aa*bb));
        if(k>=lo&&k<=hi) top=std::max(top,corr[k]);
    }
    if(top<.64) return {};
    for(int k=lo;k<=hi;++k) {
        if(corr[k]<corr[k-1]||corr[k]<corr[k+1]||corr[k]<std::max(.64,top*.91)) continue;
        double den=2*corr[k]-corr[k-1]-corr[k+1];
        double frac=den>1e-8?0.5*(corr[k+1]-corr[k-1])/den:0.;
        return {double(rate)/(k+frac),corr[k]};
    }
    return {};
}
inline double roomLevel(const std::vector<float>& audio,unsigned rate) {
    if(audio.size()<rate || audio.size()>30ULL*rate) return -160;
    std::vector<double> frames;
    const size_t hop=rate/20;
    for(size_t i=0;i+hop<=audio.size();i+=hop) {
        double energy=0;
        for(size_t j=i;j<i+hop;++j) energy+=double(audio[j])*audio[j];
        frames.push_back(powerDb(energy/hop));
    }
    const double mid=quantile(frames,.5);
    if(mid<=-120||mid>-30 || quantile(frames,.9)-quantile(frames,.1)>12) return -160;
    return mid;
}
struct Frame {
    double sec, level, presenceDb, highDb, rumbleDb;
    Pitch pitch;
    bool voiced{}, active{};
};
inline Result analyze(const std::vector<float>& x,unsigned rate,double roomDb=-160,bool roomSupplied=false, std::stop_token stop={}) {
    app::detail::checkpoint(stop);
    Result a;
    a.roomKnown=roomSupplied&&roomDb>-120&&roomDb<=-30;
    if(a.roomKnown) a.roomDb=roomDb;
    else a.warnings.emplace_back(roomSupplied?"ROOM_UNRELIABLE":"NO_ROOM_SAMPLE");
    unsigned hop=rate/100, window=4*hop;
    std::vector<double> lp(x.size()), bass(x.size()), presence(x.size()), hiss(x.size());
    LowPass lp1(rate,2400),lp2(rate,2400),low(rate,65),low2(rate,65);
    LowPass lower(rate,1700),upper(rate,4400),split(rate,5300),split2(rate,5300);
    size_t flat=0, clipped=0;
    for(size_t i=0;i<x.size();++i) {
        if((i&8191)==0) app::detail::checkpoint(stop);
        double s=x[i]; a.samplePeak=std::max(a.samplePeak,std::abs(s));
        lp[i]=lp2.tick(lp1.tick(s)); bass[i]=low2.tick(low.tick(s));
        presence[i]=upper.tick(s)-lower.tick(s);
        double y=s-split.tick(s); hiss[i]=y-split2.tick(y);
        if(std::abs(s)>=.995 && (flat==0||std::abs(s-x[i-1])<.00004)) ++flat;
        else flat=std::abs(s)>=.995?1:0;
        if(flat==4) {
            if(clipped++<16) a.events.push_back({double(i-3)/rate,double(i+1)/rate,"flat_top"});
        }
    }
    if(a.samplePeak>=.98) a.warnings.emplace_back("NEAR_FULL_SCALE");
    if(clipped) a.warnings.emplace_back("SUSPECT_CLIPPING");
    a.severe=(clipped>=3||a.samplePeak>1.0001);
    std::vector<Frame> frames;
    std::vector<double> levels,f0s,voicedLevels,presences,basses;
    for(size_t i=0;i+window<=x.size();i+=hop) {
        app::detail::checkpoint(stop);
        double sum=0,b=0,p=0,h=0;
        for(size_t k=i;k<i+window;++k) {
            sum+=double(x[k])*x[k]; b+=bass[k]*bass[k]; p+=presence[k]*presence[k]; h+=hiss[k]*hiss[k];
        }
        double level=powerDb(sum/window);
        std::vector<double> down; down.reserve(window/6+1);
        for(size_t k=i;k<i+window;k+=6) down.push_back(lp[k]);
        Pitch pitch=level>-66?periodicity(down,rate/6):Pitch{};
        auto ratio=[&](double n){return powerDb(n/std::max(sum,1e-15));};
        bool voiced=pitch.hz>0&&level>std::max(-63.,a.roomDb+7.);
        Frame f{double(i)/rate,level,ratio(p),ratio(h),ratio(b),pitch,voiced,voiced};
        if(voiced) {
            f0s.push_back(pitch.hz); voicedLevels.push_back(level); presences.push_back(f.presenceDb); basses.push_back(f.rumbleDb);
            if(f.rumbleDb>-12&&pitch.hz>120) ++a.rumbleFrames;
            if(f.presenceDb<-10) ++a.lowPresenceFrames;
        }
        frames.push_back(f);
    }
    // Rescue short unpitched consonants/breaths adjoining pitched material.
    for(size_t i=0;i<frames.size();++i) {
        auto& f=frames[i];
        if(f.voiced||f.level<std::max(-64.,a.roomDb+4.)) continue;
        for(size_t k=i>18?i-18:0;k<std::min(i+19,frames.size());++k) {
            if(frames[k].voiced) { f.active=true; break; }
        }
    }
    for(size_t i=0;i<frames.size();) {
        if(!frames[i].active) { ++i; continue; }
        size_t begin=i;
        while(i<frames.size()&&frames[i].active) {
            levels.push_back(frames[i].level); ++i;
        }
        if(a.events.size()<64) a.events.push_back({frames[begin].sec,frames[i-1].sec+.01,"active"});
    }
    for(size_t i=0;i<frames.size();) {
        if(!frames[i].active||frames[i].highDb<-3||frames[i].voiced) { ++i; continue; }
        size_t begin=i;
        while(i<frames.size()&&frames[i].active&&!frames[i].voiced&&frames[i].highDb>=-3) ++i;
        if(i-begin<3||i-begin>28) continue;
        double contrast=-1e9;
        for(size_t k=begin>22?begin-22:0;k<std::min(i+22,frames.size());++k)
            if(frames[k].voiced) contrast=std::max(contrast,frames[begin].highDb-frames[k].highDb);
        if(contrast>7) {
            ++a.sibilants;
            if(a.events.size()<96) a.events.push_back({frames[begin].sec,frames[i-1].sec+.01,"high_unvoiced_contrast"});
        }
    }
    // A fully occupied 8.000 s input has 797 complete analysis windows.
    // Account for the final window's support once, not once per overlapping frame.
    a.activeSec=levels.size()*.01; a.voicedSec=f0s.size()*.01;
    if(!frames.empty() && frames.back().active) {
        a.activeSec+=.03;
        if(frames.back().voiced) a.voicedSec+=.03;
        for(auto e=a.events.rbegin();e!=a.events.rend();++e) {
            if(e->tag=="active" && std::abs(e->endSec-frames.back().sec-.01)<.00001) {
                e->endSec+=.03; break;
            }
        }
    }
    a.medianF0=f0s.empty()?0:quantile(f0s,.5);
    a.levelMedian=quantile(voicedLevels,.5);
    a.levelSpread=quantile(voicedLevels,.9)-quantile(voicedLevels,.1);
    a.medianPresence=quantile(presences,.5); a.lowRatio=quantile(basses,.5);
    a.sustained=a.voicedSec>=1.5 && a.medianF0>0&&
        (quantile(f0s,.9)-quantile(f0s,.1))<.035*a.medianF0&&a.levelSpread<3;
    if(a.sustained) a.warnings.emplace_back("SUSTAINED_TONE");
    if(a.voicedSec<2.) a.warnings.emplace_back("NO_RELIABLE_VOICING");
    if(a.activeSec<8.) a.warnings.emplace_back("TOO_SHORT");
    if(a.severe) a.warnings.emplace_back("RECORD_AGAIN_CLIPPING");
    a.usable=a.activeSec>=8 && a.voicedSec>=2 && !a.severe && !a.sustained;
    return a;
}
} // namespace voxgleam::analysis
