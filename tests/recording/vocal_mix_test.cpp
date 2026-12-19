#include "core/use_case/vocal_mix.hpp"
#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>

namespace {
namespace mix=voxgleam::app::vocal_mix;
using mix::Status;

void check(bool ok,const char* why) {
    if(!ok) {std::cerr<<why<<'\n';std::exit(1);}
}
std::uint32_t le(const std::vector<char>& bytes,std::size_t at,unsigned size) {
    std::uint32_t out{};
    for(unsigned i=0;i<size;++i) out|=std::uint32_t(static_cast<unsigned char>(bytes.at(at+i)))<<(8*i);
    return out;
}
std::int32_t packed24(const std::vector<char>& wav,std::size_t i,unsigned lane) {
    const auto code=le(wav,44+i*6+lane*3,3);
    return static_cast<std::int32_t>(code)-((code&0x800000)?0x1000000:0);
}
void empty(const mix::Rendered& result,Status status,const char* why) {
    check(result.status==status && result.wav.empty(),why);
}
}

int main() {
    const std::array<float,3> left{.125f,.25f,-.125f}, right{-.375f,.125f,.25f};
    const std::array<float,3> backing{.125f,-.25f,.125f};
    constexpr auto origin=(std::uint64_t{1}<<33)+1;
    for(const unsigned rate:{44100u,48000u}) {
        const mix::PrintedVocal voice{{rate,left,right},origin+1};
        const mix::Backing bed{{rate,backing,{}},origin};
        const auto result=mix::render(voice,bed);
        check(result.status==Status::ready && result.startFrame==origin && result.frames==4 &&
              result.samplePeak==.625 && result.wav.size()==68,
              "union has one explicit origin and exact sample peak");
        check(le(result.wav,22,2)==2 && le(result.wav,24,4)==rate &&
              le(result.wav,32,2)==6 && le(result.wav,34,2)==24 && le(result.wav,40,4)==24,
              "canonical PCM24 interleaved stereo header");
        // Independent integer oracle: each unit is an eighth of full scale.
        const std::array<int,4> l{1,-1,3,-1}, r{1,-5,2,2};
        for(unsigned i=0;i<l.size();++i) {
            check(packed24(result.wav,i,0)==l[i]*1048576 &&
                  packed24(result.wav,i,1)==r[i]*1048576,"correct overlapping samples and left/right");
        }
        const auto repeat=mix::render(voice,bed);
        check(repeat.wav==result.wav,"deterministic complete mix bytes");
        const auto wetOnly=mix::render(voice);
        check(wetOnly.status==Status::ready && wetOnly.startFrame==origin+1 && wetOnly.frames==3 &&
              packed24(wetOnly.wav,0,0)==1048576 && packed24(wetOnly.wav,0,1)==-3145728,
              "one Wet only, no extra vocal or downmix");
        const mix::Backing lateStereo{{rate,backing,right},origin+5};
        const auto later=mix::render(voice,lateStereo);
        check(later.status==Status::ready && later.frames==7 && packed24(later.wav,3,0)==0 &&
              packed24(later.wav,3,1)==0 && packed24(later.wav,4,0)==1048576 &&
              packed24(later.wav,4,1)==-3145728,"explicit silence gap; stereo backing remains stereo");
    }
    check(left==std::array<float,3>{.125f,.25f,-.125f} &&
          right==std::array<float,3>{-.375f,.125f,.25f} &&
          backing==std::array<float,3>{.125f,-.25f,.125f},"source audio is unchanged");

    const mix::PrintedVocal good{{48000,left,right},1};
    empty(mix::render(good,mix::Backing{{44100,backing,{}},0}),Status::rateMismatch,"no implicit resampler");
    empty(mix::render(mix::PrintedVocal{{96000,left,right},0}),Status::unsupportedRate,"known native rates only");
    empty(mix::render(mix::PrintedVocal{{48000,left,{}},0}),Status::invalidSource,"Wet must contain two lanes");
    empty(mix::render(good,mix::Backing{{48000,backing,std::span(right).first(1)},0}),
          Status::invalidSource,"mismatched backing channels rejected");
    empty(mix::render(mix::PrintedVocal{{48000,left,right},std::numeric_limits<std::uint64_t>::max()-1}),
          Status::invalidTimeline,"absolute range may not overflow");
    empty(mix::render(good,mix::Backing{{48000,backing,{}},(48000ull*180)+1}),
          Status::invalidTimeline,"current in-memory preview bound applies to the union before allocation");
    auto nan=std::numeric_limits<float>::quiet_NaN();
    empty(mix::render(good,mix::Backing{{48000,std::span(&nan,1),{}},0},{1.,0.}),
          Status::nonFinite,"invalid audio is rejected even when muted");
    empty(mix::render(good,{}, {1.01,1.}),Status::invalidGain,"never boost implicitly");
    empty(mix::render(good,{}, {0.,-1.}),Status::invalidGain,"negative attenuation rejected");
    std::stop_source cancellation; cancellation.request_stop();
    empty(mix::render(good,{}, {}, cancellation.get_token()),Status::cancelled,"cancelled render exposes no bytes");

    const std::array<float,2> loud{.75f,-.75f};
    const mix::PrintedVocal fullVoice{{48000,loud,loud},0};
    const mix::Backing fullBed{{48000,loud,{}},0};
    const auto clipped=mix::render(fullVoice,fullBed);
    empty(clipped,Status::wouldClip,"no clipped, limited or normalized WAV");
    check(clipped.samplePeak==1.5,"report exact pre-quantization peak for manual attenuation");
    const auto trimmed=mix::render(fullVoice,fullBed,{.5,.5});
    check(trimmed.status==Status::ready && trimmed.samplePeak==.75 &&
          packed24(trimmed.wav,0,0)==6291456 && packed24(trimmed.wav,1,1)==-6291456,
          "the requested attenuation is applied exactly, not equal-loudness matching");

    const std::array<float,2> ends{-1.f,8388607.f/8388608.f};
    const auto edges=mix::render(mix::PrintedVocal{{44100,ends,ends},0});
    check(edges.status==Status::ready && packed24(edges.wav,0,0)==-8388608 &&
          packed24(edges.wav,1,1)==8388607,"signed PCM24 positive and negative edges preserved");
    const std::array<float,1> plusOne{1.f};
    empty(mix::render(mix::PrintedVocal{{44100,plusOne,plusOne},0}),Status::wouldClip,
          "positive full scale exceeds signed PCM24 by one LSB; no clamping");
    std::cout<<"PASS P1 offline mix: one Wet, optional aligned backing, canonical stereo PCM24, bounds and fail-closed peaks\n";
}
