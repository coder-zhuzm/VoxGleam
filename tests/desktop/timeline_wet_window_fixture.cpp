// SPDX-License-Identifier: MIT
// C++20 -I. -Icore/dsp/include; fresh local private scratch directory only.
#include "apps/desktop/timeline_wet_window.hpp"
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <tuple>

namespace w=voxgleam::desktop::timeline_wet_window;
namespace t=voxgleam::timeline;
namespace fs=std::filesystem;
using Ready=w::Status;
using Saved=w::io::SaveStatus;
namespace {
unsigned checks{};
void expect(bool b,const char* why) {
    ++checks;if(!b){std::cerr<<"FAIL "<<why<<'\n';std::exit(1);}
}
using Bytes=std::vector<char>;
Bytes bytes(const fs::path& p) {
    std::ifstream in(p,std::ios::binary);return {std::istreambuf_iterator<char>(in),{}};
}
std::int32_t pcm(std::span<const char> data,std::size_t at) {
    std::uint32_t cu{};
    for(unsigned i=0;i<3;++i)cu|=std::uint32_t(static_cast<unsigned char>(data[at+i]))<<(8*i);
    return cu<0x800000?std::int32_t(cu):std::int32_t(cu)-0x1000000;
}
constexpr int unit(unsigned seed,t::Frame frame,bool right) {
    if(seed==1 && frame==5)return right?0x7fffff:-0x800000; // full signed PCM24 precision
    return int(seed*307u+frame*19u)*(right?-4:3);
}
}
int main(int argc,char** argv) {
    if(argc!=2 || !fs::is_empty(argv[1]))return 2;
    const auto root=fs::canonical(argv[1]);
    const auto originalRaw=root/"raw.wav",originalWet=root/"wet.wav";
    std::ofstream(originalRaw,std::ios::binary)<<"SYNTHETIC OWNED RAW";
    std::ofstream(originalWet,std::ios::binary)<<"SYNTHETIC OWNED WET";
    const auto rawBefore=bytes(originalRaw),wetBefore=bytes(originalWet);
    const t::SourceStamp a{1,19,48000,900,40},b{2,37,48000,11,55};
    const std::array stamps{a,b};
    const std::array base{t::Clip{8,a,{2,10},100},t::Clip{9,b,{5,13},110},t::Clip{10,a,{0,2},150}};
    auto e=t::Editor::create(48000,base,stamps);
    expect(e&&e->split(1,8,104,stamps)==t::Status::ok&&e->trim(2,11,{105,107},stamps)==t::Status::ok,
           "actual split then non-ripple trim");
    const w::Window selected{{{4},10,3,22},87,92,{103,115}};
    using Read=std::tuple<unsigned,t::Frame,std::size_t>;
    std::vector<Read> reads;
    std::stop_source* cancel=nullptr;
    bool shortRead=false, incomplete=false, replaceLease=false;
    t::Id replacement{};
    auto port=[&](unsigned seed) -> w::ReadWet {
        return [&,seed](t::Frame relative,std::span<float> l,std::span<float> r,std::stop_token) {
            reads.emplace_back(seed,relative,l.size());
            if(cancel)cancel->request_stop();
            for(std::size_t i=0;i<l.size();++i) {
                l[i]=float(unit(seed,relative+i,false))/8388608.f;
                if(!incomplete)r[i]=float(unit(seed,relative+i,true))/8388608.f;
            }
            if(replaceLease)++replacement;
            return shortRead?l.size()-1:l.size();
        };
    };
    const auto actual=[&](w::Window active) {
        return w::Observation{active,&*e,{{{a,91+replacement},port(1)},{{b,92},port(2)}}};
    };
    const auto live=[&]{return actual(selected);};
    auto first=w::preview(selected,live);
    expect(first.status==Ready::ready&&first.authority.current(live())&&first.rendered.startFrame==103&&
           first.rendered.frames==12&&first.rendered.wav.size()==44+12*6,"selected timed WAV");
    expect(reads==std::vector<Read>{{1,5,1},{1,7,2},{2,5,5}},"read only addressed Wet intervals in source-relative frames");
    const std::array<std::pair<unsigned,unsigned>,12> expected{{
        {1,5},{0,0},{1,7},{1,8},{0,0},{0,0},{0,0},{2,5},{2,6},{2,7},{2,8},{2,9}}};
    for(std::size_t i=0;i<expected.size();++i) {
        const auto [seed,frame]=expected[i];
        expect(pcm(first.rendered.wav,44+6*i)==(seed?unit(seed,frame,false):0)&&
               pcm(first.rendered.wav,47+6*i)==(seed?unit(seed,frame,true):0),
               "exact stereo including signed endpoints, trim gap and clipped boundary");
    }
    auto gaps=selected;gaps.extent={107,110};++gaps.selection;
    reads.clear();const auto silence=w::preview(gaps,[&]{return actual(gaps);});
    expect(silence.status==Ready::ready&&silence.rendered.frames==3&&reads.empty()&&
           std::ranges::all_of(std::span(silence.rendered.wav).subspan(44),[](char c){return c==0;}),
           "gap-only selection generates intentional silence without source reads");
    auto longW=selected;longW.extent={0,48000u*180u+1u};
    expect(w::preview(longW,[&]{return actual(longW);}).status==Ready::invalidExtent&&reads.empty(),
           "180-second cap precedes allocation or read");
    auto same=selected;++same.owner;
    expect(w::preview(same,live).status==Ready::staleEdit&&reads.empty(),"wrong workspace same project");
    auto missing=[&]{auto s=live();s.wet[1].identity.stamp.revision++;return s;};
    expect(w::preview(selected,missing).status==Ready::unavailableSource&&reads.empty(),"wrong take version stopped before reads");
    auto duplicate=[&]{auto s=live();s.wet[1]=s.wet[0];return s;};
    expect(w::preview(selected,duplicate).status==Ready::invalidArrangement&&reads.empty(),"ambiguous take is not rebound");

    shortRead=true;
    expect(w::preview(selected,live).status==Ready::unavailableSource,"short verified read fails closed");shortRead=false;
    incomplete=true;
    expect(w::preview(selected,live).status==Ready::mixRejected,"omitted channel cannot slip through as silence");incomplete=false;
    replaceLease=true;
    const auto stale=w::preview(selected,live);
    expect(stale.status==Ready::staleEdit&&stale.rendered.wav.empty()&&!first.authority.current(live()),
           "late exact source reuse invalidates analysis without publishing partial WAV");replaceLease=false;
    std::stop_source stop;cancel=&stop;
    expect(w::preview(selected,live,stop.get_token()).status==Ready::cancelled,"read cancellation has no preview");cancel=nullptr;
    unsigned observations{};
    const auto afterRender=[&] {
        auto s=live();if(++observations==3)++s.active.selection;return s;
    };
    expect(w::preview(selected,afterRender).status==Ready::staleEdit,"obsolete selection discarded after rendering");

    observations=0;std::stop_source postRender;
    const auto stopAfterRender=[&]{
        if(++observations==3)postRender.request_stop();
        return live();
    };
    expect(w::preview(selected,stopAfterRender,postRender.get_token()).status==Ready::cancelled,
           "cancellation at final adoption wins even with unchanged scope");
    const t::SourceStamp longTake{3,70,44100,50,16384};
    constexpr auto endOfTime=t::maxFrame;
    const std::array longCatalog{longTake};
    const std::array longClips{t::Clip{70,longTake,{30,9030},endOfTime-9000}};
    const auto longEditor=t::Editor::create(44100,longClips,longCatalog);
    expect(bool(longEditor),"large source at exact max timeline endpoint");
    const w::Window boundary{{{8},11,1,23},88,93,{endOfTime-8997,endOfTime}};
    reads.clear();
    const auto chunked=w::preview(boundary,[&]{
        return w::Observation{boundary,&*longEditor,{{{longTake,192},port(3)}}};
    });
    expect(chunked.status==Ready::ready && chunked.rendered.startFrame==endOfTime-8997 &&
           chunked.rendered.frames==8997 && reads==std::vector<Read>{{3,33,8192},{3,8225,805}} &&
           pcm(chunked.rendered.wav,44+6*8191)==unit(3,8224,false) &&
           pcm(chunked.rendered.wav,44+6*8192)==unit(3,8225,false) &&
           pcm(chunked.rendered.wav,47+6*8996)==unit(3,9029,true),"chunk seams and uint64-max extent preserve exact PCM");

    const w::ExportChoice choice{selected,{7,80,root/"selection.wav",true}};
    const auto exportLive=[&]{return w::ExportObservation{choice,live()};};
    reads.clear();
    expect(w::saveSelection({choice,false},exportLive).result.status==Saved::cancelled&&reads.empty(),
           "preview does not authorize export");
    auto denied=choice;denied.destination.verifiedPrivateLocal=false;
    expect(w::saveSelection({denied,true},exportLive).result.status==Saved::invalidDestination&&reads.empty(),
           "unapproved destination rejected");
    const auto saved=w::saveSelection({choice,true},exportLive);
    expect(saved.result.status==Saved::saved && saved.result.file && saved.result.file->startFrame==103 &&
           saved.result.file->frames==12 && bytes(choice.destination.path)==first.rendered.wav &&
           reads==std::vector<Read>{{1,5,1},{1,7,2},{2,5,5}},"fresh exact WAV export re-reads authorized selection");
    expect(w::saveSelection({choice,true},exportLive).result.status==Saved::alreadyExists &&
           bytes(choice.destination.path)==first.rendered.wav,"existing export not overwritten");
    for(unsigned mode=0;mode<2;++mode) {
        auto late=choice;late.destination.path=root/(mode==0?"retired-folder.wav":"replaced-lease.wav");
        observations=0;
        const auto observed=[&]{
            auto r=w::ExportObservation{late,live()};
            if(++observations==5) {
                if(mode==0)++r.choice.destination.folderIdentity;
                else ++r.sources.wet[0].identity.exactLease;
            }
            return r;
        };
        const auto failed=w::saveSelection({late,true},observed);
        expect(failed.result.status==Saved::stale && observations==5 && !fs::exists(late.destination.path),
               "late chooser or lease revocation cannot publish after staging");
    }
    expect(bytes(originalRaw)==rawBefore && bytes(originalWet)==wetBefore &&
           std::distance(fs::directory_iterator(root),fs::directory_iterator{})==3,
           "original files untouched; only explicit selected WAV published");
    std::cout<<"PASS "<<checks<<" multi-clip Wet window checks\n";
}
