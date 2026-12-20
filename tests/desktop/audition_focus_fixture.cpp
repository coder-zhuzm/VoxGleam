#include "core/playback/audition_focus.hpp"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <vector>

namespace {
using voxgleam::playback::suggestAuditionFocus;
void check(bool ok,const char* why) { if (!ok) throw std::runtime_error(why); }

std::vector<float> voiced(unsigned rate,unsigned seconds) {
    std::vector<float> clip(std::size_t(rate)*seconds);
    for(std::size_t i=0;i<clip.size();++i) {
        const auto t=double(i)/rate;
        const auto phase=2*std::numbers::pi*175.*t+.2*std::sin(6.*t);
        clip[i]=float(.22*std::sin(phase)+.035*std::sin(2*phase)+.01*std::sin(5*phase));
    }
    return clip;
}

void addBand(std::vector<float>& clip,unsigned rate,double start,double end,float scale) {
    for(std::size_t i=std::size_t(start*rate);i<std::size_t(end*rate);++i)
        clip[i]+=scale*float(std::sin(2*std::numbers::pi*6200.*double(i)/rate));
}

void verify(unsigned rate) {
    auto dry=voiced(rate,12), local=dry;
    addBand(local,rate,6.125,8.125,.012f);
    const auto originalDry=dry,originalLocal=local;
    for (unsigned seconds:{3,2,4}) {
        const auto found=suggestAuditionFocus(dry,local,rate,seconds);
        const auto reversed=suggestAuditionFocus(local,dry,rate,seconds);
        check(bool(found) && bool(reversed),"localized otherwise subtle band not found");
        check(found->range==reversed->range,"anonymous pair order changed the result");
        const auto begin=found->range.startFrame,end=begin+found->range.frameCount;
        check(found->range.frameCount==std::size_t(seconds)*rate && begin%(rate/4)==0 && end<=dry.size(),
              "unaligned or out of bounds window");
        check(begin>=std::size_t(rate)*4 && begin<=std::size_t(rate)*6+rate/4 &&
              end>=std::size_t(rate)*8 && end<=std::size_t(rate)*11,
              "window does not contain local difference");
        check(found->windowResidualDb>=-40 && found->windowResidualDb-found->excerptResidualDb>=3 &&
              found->activeFraction==1,"window did not meet reported objective bounds");
        std::printf("%u Hz / %u s: start=%llu, residual=%.2f dB, all=%.2f dB, active=%.2f\n",rate,seconds,
                    static_cast<unsigned long long>(begin),found->windowResidualDb,found->excerptResidualDb,found->activeFraction);
    }
    // The last 0.2 s (+ a possible sub-block remainder) lies beyond the
    // last grid-aligned window, but is still a legitimate suffix to compare.
    for (const std::size_t extra : {std::size_t(rate/5),std::size_t(rate/5+17)}) {
        auto tail=voiced(rate,13);
        tail.resize(12ULL*rate+extra);
        auto variant=tail;
        for (std::size_t i=12ULL*rate;i<variant.size();++i)
            variant[i]+=.04f*float(std::sin(2*std::numbers::pi*6200.*double(i)/rate));
        for (unsigned seconds:{2,3,4}) {
            const auto cue=suggestAuditionFocus(tail,variant,rate,seconds);
            const auto swapped=suggestAuditionFocus(variant,tail,rate,seconds);
            check(cue && swapped && cue->range==swapped->range &&
                  cue->range.frameCount==std::size_t(rate)*seconds &&
                  cue->range.startFrame+cue->range.frameCount==tail.size(),
                  "final audible-band burst missed beyond last grid window");
        }
        // Changes outside joint activity may not
        // turn a predominantly silent terminal window into a suggestion.
        std::fill(tail.begin()+9ULL*rate,tail.end(),0.f);
        check(!suggestAuditionFocus(tail,variant,rate),"inactive tail became a cue");
    }
    const auto same=suggestAuditionFocus(dry,local,rate);
    check(same && same->range==suggestAuditionFocus(dry,local,rate,3)->range,"default is not deterministic 3 seconds");
    check(originalDry==dry && originalLocal==local,"focus mutated output audio");
    check(!suggestAuditionFocus(dry,dry,rate),"identical pair yielded a window");
    auto pureGain=dry; for (auto& v:pureGain) v*=.7943282f;
    check(!suggestAuditionFocus(dry,pureGain,rate),"pure gain yielded a window");
    for (auto& v:pureGain) v=-v;
    check(!suggestAuditionFocus(dry,pureGain,rate),"signed pure gain yielded a window");
    auto uniform=dry; addBand(uniform,rate,0,12,.012f);
    check(!suggestAuditionFocus(dry,uniform,rate),"near-uniform shape-change forced a special window");
    auto faint=dry; addBand(faint,rate,6.125,8.125,.00045f);
    check(!suggestAuditionFocus(dry,faint,rate),"a localized but tiny residual forced a window");
    auto silenceAtEnd=dry; std::fill(silenceAtEnd.begin()+6*rate,silenceAtEnd.end(),0.f);
    auto noisyTail=silenceAtEnd; addBand(noisyTail,rate,6.125,8.125,.25f);
    check(!suggestAuditionFocus(silenceAtEnd,noisyTail,rate),"difference outside joint activity yielded a window");
    auto sparse=dry, sparseOther=dry;
    // Six near-full-scale click samples in each 50 ms block, for three
    // seconds of otherwise silent audio. High block RMS alone is not
    // enough to call this a supported three-second comparison.
    for (std::size_t i=6*rate;i<9*rate;++i) {
        const auto time=double(i)/rate;
        const bool click=(i%(rate/20))<6;
        const auto first=click?float(.99*std::sin(2*std::numbers::pi*7800.*time)):0.f;
        const auto change=click && time>=6.125 && time<8.125
            ?float(.3*std::sin(2*std::numbers::pi*3300.*time)):0.f;
        sparse[i]=first;
        sparseOther[i]=std::clamp(first+change,-1.f,1.f);
    }
    check(!suggestAuditionFocus(sparse,sparseOther,rate),"sparse clicks falsely yielded a window");
    check(!suggestAuditionFocus(sparseOther,sparse,rate),"sparse clicks in reverse pair falsely yielded a window");
    auto shortVoice=silenceAtEnd;
    std::fill(shortVoice.begin()+rate/2,shortVoice.end(),0.f);
    auto shortVariant=shortVoice; addBand(shortVariant,rate,0,.5,.06f);
    check(!suggestAuditionFocus(shortVoice,shortVariant,rate),"window with too few active frames passed");
    auto lowLevel=dry; for(auto& v:lowLevel) v*=.0005f;
    auto lowLevelVariant=lowLevel; addBand(lowLevelVariant,rate,6,8,.0002f);
    check(!suggestAuditionFocus(lowLevel,lowLevelVariant,rate),"low level noise forced a window");
    check(!suggestAuditionFocus(dry,local,96000) && !suggestAuditionFocus(dry,local,0) &&
          !suggestAuditionFocus(dry,local,rate,1) && !suggestAuditionFocus(dry,local,rate,5),
          "unsupported sample rate or window duration accepted");
    const auto shortFrame=std::span<const float>(dry).first(3*rate-1);
    check(!suggestAuditionFocus(dry,shortFrame,rate) && !suggestAuditionFocus(shortFrame,shortFrame,rate),
          "mismatched/short frames accepted");
    auto bad=local;
    bad.back()=std::numeric_limits<float>::infinity();
    check(!suggestAuditionFocus(dry,bad,rate),"non-finite tail accepted");
    bad.back()=1.5f;
    check(!suggestAuditionFocus(dry,bad,rate),"out of range tail accepted");
    std::stop_source cancelled;
    cancelled.request_stop();
    check(!suggestAuditionFocus(dry,local,rate,3,cancelled.get_token()),"cancelled scan returned a result");
}

void longCase() {
    using Clock=std::chrono::steady_clock;
    constexpr unsigned rate=48000, seconds=voxgleam::app::maxSelectionSeconds;
    auto dry=voiced(rate,seconds), local=dry;
    addBand(local,rate,seconds-2.625,seconds-.625,.012f);
    double elapsed[3]{};
    for (double& ms:elapsed) {
        const auto start=Clock::now();
        const auto found=suggestAuditionFocus(dry,local,rate);
        ms=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
        check(found && found->range.startFrame>=std::size_t(rate)*(seconds-5) &&
              found->range.startFrame+found->range.frameCount<=dry.size(),"max-length scan lost the near-end block");
    }
    dry.push_back(0.f); local.push_back(0.f);
    check(!suggestAuditionFocus(dry,local,rate),"more than 180 seconds accepted");
    std::printf("180s/48k pair: scan ms (three repetitions) %.2f / %.2f / %.2f; block scratch ceiling %zu bytes\n",
                elapsed[0],elapsed[1],elapsed[2],seconds*20*sizeof(voxgleam::playback::focus_detail::Block));
}
}
int main() try {
    verify(44100); verify(48000); longCase();
    std::puts("PASS anonymous objective focus and no-focus controls");
    return 0;
} catch(const std::exception& ex) {
    std::fprintf(stderr,"FAIL: %s\n",ex.what());
    return 1;
}
