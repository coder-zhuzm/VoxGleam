#include "apps/desktop/apple_mp3_waveform_candidate.hpp"
#include <cstdio>
#include <cstdlib>
#include <limits>

namespace candidate=voxgleam::desktop::apple_mp3_candidate;
namespace impl=candidate::detail;
namespace mp=voxgleam::rack::mp3probe;
namespace dd=voxgleam::app::detail;
using voxgleam::rack::BackingPreview;
using Blob=std::vector<std::uint8_t>;

void check(bool ok,const char* message) {
    if (!ok) { std::fprintf(stderr,"FAIL: %s\n",message); std::exit(1); }
}
template<class Error,class Action> bool rejects(Action action) {
    try { action(); return false; } catch (const Error&) { return true; }
}
void big(Blob& bytes,std::size_t at,std::uint32_t n) {
    for (unsigned i=0;i<4;++i) bytes.at(at+i)=static_cast<std::uint8_t>(n>>(24-8*i));
}
Blob frame(bool is48,bool mono,unsigned bitrateIndex=9) {
    std::array<std::uint8_t,4> word{0xff,0xfb,static_cast<std::uint8_t>((bitrateIndex<<4)|(is48?4:0)),
                                 static_cast<std::uint8_t>(mono?0xc0:0)};
    const auto shape=mp::frameHeader(word);
    check(bool(shape),"synthetic structural header");
    Blob b(shape->bytes,0);
    std::copy(word.begin(),word.end(),b.begin());
    return b;
}
void add(Blob& target,impl::Bytes source) {
    target.insert(target.end(),source.begin(),source.end());
}
Blob id3(unsigned bytes) {
    Blob b(10+bytes,0);
    b[0]='I'; b[1]='D'; b[2]='3'; b[3]=4;
    for (unsigned i=0;i<4;++i) b[6+i]=static_cast<std::uint8_t>((bytes>>(21-7*i))&127u);
    return b;
}
void putV1(Blob& bytes) {
    Blob tag(128,0);
    tag[0]='T'; tag[1]='A'; tag[2]='G';
    add(bytes,tag);
}
void packetCases() {
    // Header/transport only; these intentionally synthetic payload bytes are
    // not real MP3 and must never be passed to a system codec by this test.
    auto stereo=id3(56);
    const auto first=frame(false,false,9), second=frame(false,false,11);
    Blob marker=first;
    for (unsigned i=0;i<4;++i) marker.at(36+i)=static_cast<std::uint8_t>("Xing"[i]);
    big(marker,40,1);
    big(marker,44,33u);
    add(stereo,marker);
    for (unsigned i=0;i<33;++i) add(stereo,(i%2==0)?first:second);
    putV1(stereo);
    const auto inspected=impl::inspect(stereo);
    check(inspected && impl::coherent(stereo,*inspected.layout),"bounded 44.1 stereo accepted");
    const auto& l=*inspected.layout;
    check(l.rate==44100 && l.channels==2 && l.audioPackets==33 && l.hasInfoFrame &&
          l.variableBitrate && l.declaredAudioPackets==33 && l.audioBegin==66+marker.size() &&
          l.audioEnd+128==stereo.size() && l.nominalPcmFrames==33*1152,
          "do not send ID3v2/Xing/ID3v1 or silently trim frames");
    impl::Cursor cursor(stereo,l);
    impl::Batch b;
    check(rejects<dd::Invalid>([&] {cursor.pull(0,b);}),"zero-size request before EOF");
    std::size_t at=l.audioBegin;
    unsigned packets=0;
    for (const auto want:{16u,100u,7u}) {
        check(cursor.pull(want,b)==impl::Pull::packets,"batch contains data");
        check(b.count==std::min(impl::batchPackets,33-packets),"limit expected batch");
        unsigned from=0;
        for (unsigned i=0;i<b.count;++i) {
            const auto& p=b.packets[i];
            const auto expected=packets%2==0?first.size():second.size();
            check(p.offset==from && p.size==expected &&
                  std::memcmp(stereo.data()+at,b.data.data()+from,expected)==0,"exact packet bytes and offsets");
            from+=p.size;
            at+=p.size;
            ++packets;
        }
        check(from==b.size,"byte size matches last described packet");
    }
    check(packets==33 && at==l.audioEnd && !cursor.complete(),"final packet is not explicit input EOF");
    check(cursor.pull(9,b)==impl::Pull::eof && b.size==0 && b.count==0 && cursor.complete(),"explicit input EOF");
    std::puts("PASS 44.1 stereo VBR: tagged shape, exact immutable batches, no tags sent, explicit EOF");

    Blob mono;
    const auto fixed=frame(true,true,10);
    for (unsigned i=0;i<4;++i) add(mono,fixed);
    const auto m=impl::inspect(mono);
    check(m && m.layout->rate==48000 && m.layout->channels==1 && !m.layout->hasInfoFrame &&
          !m.layout->variableBitrate && !m.layout->declaredAudioPackets && m.layout->audioBegin==0,
          "48 kHz mono CBR without tags");
    impl::Cursor cancelled(mono,*m.layout);
    check(cancelled.pull(1,b)==impl::Pull::packets && b.count==1 && !cancelled.complete(),"first mono packet");
    std::stop_source stop;
    stop.request_stop();
    check(rejects<dd::Cancelled>([&]{cancelled.pull(1,b,stop.get_token());}) && !cancelled.complete() &&
          b.count==0 && b.size==0 && impl::inspect(mono,stop.get_token()).fault==mp::Fault::cancelled,
          "stop yields no further receipt or packets");
    auto fake=*m.layout;
    fake.audioEnd=mono.size()+1;
    check(rejects<dd::Invalid>([&]{impl::Cursor bad(mono,fake);}),"refuse inconsistent verified span");
    fake=*m.layout;
    fake.audioEnd-=1;
    check(rejects<dd::Invalid>([&]{impl::Cursor bad(mono,fake); bad.pull(16,b);}),
          "forged truncated span does not leak final packet");
    mono.pop_back();
    check(impl::inspect(mono).fault==mp::Fault::truncatedFrame,"truncated MP3 rejects");
    std::puts("PASS 48 mono CBR: untagged, cooperative cancel, malformed span and truncation");

    auto wrongCount=stereo;
    big(wrongCount,66+44,35u);
    check(impl::inspect(wrongCount).fault==mp::Fault::declaredPacketCountMismatch,"Xing count mismatch");
    std::puts("PASS inconsistent declared packet count rejects");
}

void bounds() {
    constexpr auto limit=mp::maxSeconds*48000u/mp::pcmFramesPerPacket;
    const auto large=frame(true,false,14);
    auto full=id3(mp::maxTagPayloadBytes);
    full.reserve(full.size()+(limit+1)*large.size()+128);
    for (unsigned i=0;i<limit;++i) add(full,large);
    putV1(full);
    const auto exactly=impl::inspect(full);
    check(exactly && exactly.layout->audioPackets==limit &&
          exactly.layout->nominalPcmFrames==48000u*300u &&
          full.size()<=impl::maxCompressedBytes,"maximal tagged 5-minute shape within byte limit");
    full.resize(full.size()-128);
    add(full,large);
    check(impl::inspect(full).fault==mp::Fault::durationOutsideLimits,"over by one MP3 packet");
    Blob oversized(impl::maxCompressedBytes+1,0);
    check(impl::inspect(oversized).fault==mp::Fault::sizeOutsideLimits,"enforce separate snapshot byte cap");
    std::puts("PASS exact 5 minutes plus max leading ID3; reject one extra MPEG packet and over-cap bytes");
}

void waveCases() {
    BackingPreview preview{};
    preview.left[0]={-.25f,.25f}; preview.right[0]={-.25f,.25f};
    impl::Wave insufficient(2,1);
    const std::array first{.5f};
    insufficient.append(first);
    check(rejects<dd::Invalid>([&]{insufficient.finish(preview,true,true);}) &&
          preview.left[0].high==.25f,"one short frame is not accepted");
    const std::array extra{.25f,.75f};
    check(rejects<dd::Invalid>([&]{insufficient.append(extra);}),"excess output rejects even if decoder keeps going");
    insufficient.append(first);
    check(rejects<dd::Invalid>([&]{insufficient.finish(preview,false,true);}) &&
          rejects<dd::Invalid>([&]{insufficient.finish(preview,true,false);}),"independent input and output EOF");
    std::stop_source stop;
    stop.request_stop();
    check(rejects<dd::Cancelled>([&]{insufficient.finish(preview,true,true,stop.get_token());}) &&
          preview.left[0].high==.25f,"cancel preserves caller's existing waveform");
    insufficient.finish(preview,true,true);
    check(preview.left[0].high==.5f && preview.right[0].high==.5f,"mono is mirrored");
    impl::Wave stereo(1280,2);
    const std::array odd{.5f,.5f,.5f};
    check(rejects<dd::Invalid>([&]{stereo.append(odd);}),"reject malformed interleaving");
    const std::array nan{0.f,std::numeric_limits<float>::quiet_NaN()};
    check(rejects<dd::Invalid>([&]{stereo.append(nan);}),"reject non-finite decoder floats");
    const std::array varied{-1.25f,.75f,.25f,-1.25f};
    for (unsigned i=0;i<640;++i) stereo.append(varied);
    stereo.finish(preview,true,true);
    for (unsigned i=0;i<640;++i) {
        const auto& l=preview.left[i];
        const auto& r=preview.right[i];
        check(l.low==-1.f && l.high==.25f && r.low==-1.f && r.high==.75f,"finite bounded stereo bins");
    }
    std::puts("PASS exact-only PCM, complete draining, cancel preserves state, finite independent channels");
}

int main() {
    static_assert(!candidate::compiled,"pure fixture must not enable the native candidate");
    packetCases();
    bounds();
    waveCases();
}
