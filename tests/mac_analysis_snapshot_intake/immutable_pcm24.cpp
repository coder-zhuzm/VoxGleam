#include "core/use_case/pcm24_snapshot.hpp"
#include <cstdlib>
#include <iostream>

using namespace voxgleam::app;
namespace ds=voxgleam::app::detail;
using Bytes=std::vector<unsigned char>;
void require(bool p) { if(!p) std::exit(EXIT_FAILURE); }
template<class Exception,class Fn> void rejects(Fn fn) {
    try { fn(); } catch(const Exception&) { return; }
    require(false);
}
void put(Bytes& b,std::size_t offset,std::uint32_t n,unsigned count) {
    for(unsigned i=0;i<count;++i) b[offset+i]=static_cast<unsigned char>(n>>(8*i));
}
Bytes wav(unsigned rate,std::size_t frames) {
    const auto length=frames*3;
    Bytes b(44+length+length%2);
    const auto text=[&](std::size_t offset,std::string_view tag) {std::copy(tag.begin(),tag.end(),b.begin()+offset);};
    text(0,"RIFF"); put(b,4,b.size()-8,4); text(8,"WAVEfmt "); put(b,16,16,4);
    put(b,20,1,2); put(b,22,1,2); put(b,24,rate,4); put(b,28,3*rate,4);
    put(b,32,3,2); put(b,34,24,2); text(36,"data"); put(b,40,length,4);
    return b;
}
Pcm24Snapshot::Owner snapshot(const Bytes& b) {
    Pcm24Snapshot::Builder builder(b.size());
    builder.append(std::span{b}.first(13));
    builder.append(std::span{b}.subspan(13));
    return std::move(builder).seal();
}
int main(int argc,char** argv) {
    if(argc!=2) return EXIT_FAILURE;
    const ds::fs::path scratch(argv[1]);
    require(ds::fs::is_directory(scratch) && ds::fs::is_empty(scratch));
    const auto file=scratch/"legacy.wav";
    for(const auto rate:{44100u,48000u}) {
        auto bytes=wav(rate,3);
        put(bytes,44,0x800000,3); put(bytes,47,0x400000,3); put(bytes,50,0x7fffff,3);
        auto owner=snapshot(bytes);
        const auto revised=owner->revision();
        {
            std::ofstream out(file,std::ios::binary|std::ios::trunc);
            out.exceptions(std::ios::failbit|std::ios::badbit);
            out.write(reinterpret_cast<const char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()));
            out.close();
        }
        const auto legacy=ds::WavSource(file).decode(SampleRange{0,3});
        const auto decoded=owner->decode({0,3});
        require(decoded.samples==legacy.samples && decoded.bits==legacy.bits &&
                decoded.format==legacy.format && decoded.rate==legacy.rate);
        require(revised.sampleRate==rate && revised.totalFrames==3 && revised.packedBytes==54);
        if(rate==48000)
            require(std::string_view(revised.sha256.data(),64)=="fbc6ddef9207ec228e6fc814e4ad4e0ef66c808630d274db0a28b096726ae0d0");
        require(owner->peaks()[239]==1.f && owner->peaks()[479]==0.5f &&
                owner->peaks()[719]==legacy.samples[2]);
        require(snapshot(bytes)->revision()==revised);
        bytes[49]=0xc0; // caller still has mutable original; owned bytes remain unchanged
        require(snapshot(bytes)->revision()!=revised && owner->revision()==revised &&
                owner->decode({1,1}).samples==std::vector<float>{0.5f});
        rejects<ds::Invalid>([&]{ (void)owner->decode({0,0}); });
        rejects<ds::Invalid>([&]{ (void)owner->decode({2,2}); });
        rejects<ds::Invalid>([&]{ (void)owner->decode({UINT64_MAX,1}); });
        std::stop_source cancelled;
        cancelled.request_stop();
        rejects<ds::Cancelled>([&]{ (void)owner->peaks(cancelled.get_token()); });
        rejects<ds::Cancelled>([&]{ (void)owner->decode({0,1},cancelled.get_token()); });
    }
    auto valid=wav(48000,1);
    for(const auto offset:{0u,4u,8u,16u,20u,22u,24u,28u,32u,34u,36u,40u,47u}) {
        auto bad=valid; bad[offset]^=1;
        rejects<ds::Invalid>([&]{ (void)snapshot(bad); });
    }
    rejects<ds::Invalid>([&]{ (void)snapshot(wav(44100,44100*180+1)); });
    rejects<ds::Invalid>([]{ Pcm24Snapshot::Builder oversized(Pcm24Snapshot::maxBytes+2); });
    Pcm24Snapshot::Builder shortBuilder(valid.size());
    shortBuilder.append(std::span{valid}.first(44));
    rejects<ds::Invalid>([&]{ (void)std::move(shortBuilder).seal(); });
    rejects<ds::Invalid>([&]{ shortBuilder.append(valid); });
    Pcm24Snapshot::Builder overfull(valid.size());
    overfull.append(valid);
    rejects<ds::Invalid>([&]{ overfull.append(valid); });
    rejects<ds::Invalid>([&]{ (void)std::move(overfull).seal(); });
    Pcm24Snapshot::Builder attempting(valid.size());
    attempting.append(valid);
    auto once=std::move(attempting).seal();
    require(once->decode({0,1}).samples==std::vector<float>{0.f});
    rejects<ds::Invalid>([&]{ (void)std::move(attempting).seal(); });
    std::stop_source stopped;
    stopped.request_stop();
    Pcm24Snapshot::Builder interrupted(valid.size());
    rejects<ds::Cancelled>([&]{ interrupted.append(valid,stopped.get_token()); });
    rejects<ds::Invalid>([&]{ (void)std::move(interrupted).seal(); });
    Pcm24Snapshot::Builder cancelledSeal(valid.size());
    cancelledSeal.append(valid);
    rejects<ds::Cancelled>([&]{ (void)std::move(cancelledSeal).seal(stopped.get_token()); });
    rejects<ds::Invalid>([&]{ (void)std::move(cancelledSeal).seal(); });
    const auto cap=snapshot(wav(48000,48000*180));
    require(cap->revision().totalFrames==8640000 && cap->revision().packedBytes==Pcm24Snapshot::maxBytes);
    std::cout<<"PASS: legacy parity, live ownership isolation, SHA-256, padding, cancellation and size caps\n";
}
