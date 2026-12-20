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
    // The preview limit is an in-memory policy, not an export limit. Emit
    // real PCM for >180s and examine it a block at a time. A and B include
    // signed endpoints and distinct channels; no whole-duration test buffer.
    constexpr t::Frame ns=48000ull*180+31, start=(1ull<<40), offset=(1ull<<35);
    const t::SourceStamp sa{17,41,48000,7,ns+offset},sb{34,66,48000,17,77};
    const std::array extended{sa,sb};
    const std::array layout{t::Clip{1,sa,{offset,offset+ns-11},start+2},t::Clip{2,sb,{5,10},start+ns-7}};
    auto le=t::Editor::create(48000,layout,extended);
    expect(bool(le),"long source and 64-bit edit position");
    const w::Window window{{{34},13,1,26},104,231,{start,start+ns}};
    auto song=w::ExportChoice{window,{18,45,root/"song.wav",true}};
    unsigned calls{};
    unsigned failure{};
    bool retired{};
    std::stop_source songStop;
    const auto sample=[](bool b,t::Frame at,bool right)->int {
        return b?(right?2709:-1023):((at%31==0)?(right?0x7fffff:-0x800000):int(at%8191)*(right?-89:47));
    };
    const auto channel=[&](bool b)->w::ReadWet {
        return [&,b](t::Frame at,std::span<float> l,std::span<float> r,std::stop_token) {
            ++calls;
            if(l.size()>8192 || l.size()!=r.size())std::abort();
            if(failure && calls==3) {
                if(failure==1)retired=true;
                if(failure==2)return l.size()-1;
                if(failure==4)songStop.request_stop();
                if(failure==5)std::ofstream(song.destination.path,std::ios::binary)<<"KEEP THIS OUTPUT";
            }
            for(std::size_t k=0;k<l.size();++k) {
                l[k]=float(sample(b,at+k,false))/8388608.f;r[k]=float(sample(b,at+k,true))/8388608.f;
            }
            if(failure==3 && calls==3)r.back()=1.f;
            return l.size();
        };
    };
    const auto songLive=[&] {
        w::Observation o{song.window,&*le,{{{sa,614},channel(false)},{{sb,733},channel(true)}}};
        if(retired)++o.active.selection;
        return w::ExportObservation{song,std::move(o)};
    };
    const auto songResult=w::saveSelection({song,true},songLive).result;
    expect(songResult.status==Saved::saved && songResult.file && songResult.file->startFrame==start &&
           songResult.file->frames==ns && songResult.samplePeak==1. && calls>1000 &&
           fs::file_size(song.destination.path)==44+ns*6,"long edit is streamed and retains absolute start receipt");
    std::ifstream input(song.destination.path,std::ios::binary);
    const auto hdr=voxgleam::recording::pcm24::header(48000,2,ns*6);
    std::array<char,44> actualHeader{};
    input.read(actualHeader.data(),actualHeader.size());
    expect(hdr==actualHeader,"single RIFF header describes the complete program");
    std::array<char,4096*6> block{};
    bool matches=true;
    for(t::Frame at=0;at<ns;) {
        const auto count=std::min<t::Frame>(4096,ns-at);
        input.read(block.data(),static_cast<std::streamsize>(count*6));
        matches=matches && bool(input);
        for(unsigned j=0;j<count && matches;++j)for(unsigned side=0;side<2;++side) {
            const auto i=at+j;
            const int expectedSample=i>=2 && i<ns-9?sample(false,offset+i-2,side):
                                     i>=ns-7 && i<ns-2?sample(true,5+i-(ns-7),side):0;
            matches=matches && pcm(block,6*j+3*side)==expectedSample;
        }
        at+=count;
    }
    expect(matches,"every stereo frame, block seam, leading/interior/trailing silence and second take checked");
    input.close();
    expect(w::saveSelection({song,true},songLive).result.status==Saved::alreadyExists,"song no overwrite");
    song.destination.path=root/"rejected.wav";
    for(failure=1;failure<=3;++failure) {
        calls=0;retired=false;
        const auto failed=w::saveSelection({song,true},songLive);
        expect(failed.result.status==(failure==1?Saved::stale:Saved::renderRejected) && !failed.result.file && !fs::exists(song.destination.path) &&
               std::distance(fs::directory_iterator(root),fs::directory_iterator{})==4,
               "late retired/short/overrange block never publishes or keeps partial stage");
    }
    failure=4;retired=false;calls=0;
    expect(w::saveSelection({song,true},songLive,songStop.get_token()).result.status==Saved::cancelled &&
           !fs::exists(song.destination.path),"mid-song cancellation discards the staged header and earlier blocks");
    failure=5;calls=0;
    expect(w::saveSelection({song,true},songLive).result.status==Saved::alreadyExists &&
           bytes(song.destination.path)==Bytes({'K','E','E','P',' ','T','H','I','S',' ','O','U','T','P','U','T'}) &&
           std::distance(fs::directory_iterator(root),fs::directory_iterator{})==5,
           "late destination collision preserves competing bytes and cleans the staged song");
    song.destination.path=root/"too-large.wav";
    failure=0;retired=false;calls=0;song.window.extent.end=start+1+(std::numeric_limits<std::uint32_t>::max()-36u)/6u;
    expect(w::saveSelection({song,true},songLive).composition==Ready::invalidExtent && calls==0 &&
           !fs::exists(song.destination.path),"unrepresentable RIFF size rejected before reads or staging");
    std::cout<<"PASS "<<checks<<" multi-clip Wet window checks\n";
}
