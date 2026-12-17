#include "core/rack/mp3_preview_worker_wire.hpp"
#include <cstdlib>
#include <iostream>

namespace w=voxgleam::rack::mp3_worker;
void check(bool ok,const char* description) {
    if(!ok) { std::cerr << "FAIL " << description << '\n'; std::exit(1); }
}
int main() {
    constexpr std::uint64_t id=0x1234567823456789ull;
    for(unsigned size:{w::minBytes,w::maxBytes}) {
        const auto request=w::encodeRequest({id,size});
        check(request.has_value(),"valid request encoded");
        const auto request2=w::decodeRequest(*request);
        check(request2 && request2->id==id && request2->bytes==size,"request exact");
    }
    check(!w::encodeRequest({0,12}) && !w::encodeRequest({id,11}) &&
          !w::encodeRequest({id,w::maxBytes+1}),"request bounds");
    auto bad=*w::encodeRequest({id,100});
    bad[20]=1;
    check(!w::decodeRequest(bad),"nonzero proof-mode/reserved byte");
    bad[20]=0; bad[4]=2;
    check(!w::decodeRequest(bad) && !w::decodeRequest(std::span(bad).first(23)),"wrong version/length");
    w::Wave wave{{48000,2,25344}};
    wave.left[0]={-.75f,.5f}; wave.right[0]={-.25f,.1f};
    const auto packet=w::encodeReply(id,wave);
    check(packet.has_value(),"valid stereo packet");
    const auto decoded=w::decodeReply(*packet,id,wave.media);
    check(decoded && decoded->left[0].low==-.75f && decoded->right[0].high==.1f,"stereo lanes exact");
    check(!w::decodeReply(*packet,id+1,wave.media) && !w::decodeReply(*packet,id,{48000,1,25344}),
          "old ticket and mismatched metadata rejected");
    std::array<std::uint8_t,w::replySize+1> over{};
    std::copy(packet->begin(),packet->end(),over.begin());
    check(!w::decodeReply(over,id,wave.media) &&
          !w::decodeReply(std::span(*packet).first(w::replySize-1),id,wave.media),"wrong envelope length");
    for(auto bits:{0x7f800000u,0x7fc00000u,0x3f800000u,0xbf800001u}) {
        auto malformed=*packet;
        w::detail::put(malformed,w::headerSize,bits,4);
        check(!w::decodeReply(malformed,id,wave.media),"bad extrema");
    }
    wave.media.channels=1;
    check(!w::encodeReply(id,wave),"mismatched mono lanes rejected");
    wave.right=wave.left;
    const auto mono=w::encodeReply(id,wave);
    check(mono && w::decodeReply(*mono,id,wave.media),"valid mono packet");
    auto different=*mono;
    w::detail::put(different,w::headerSize+8*voxgleam::rack::backingPreviewBins,0,4);
    check(!w::decodeReply(different,id,wave.media),"mono peer disagreement rejected");
    wave.media.frames=25343;
    check(!w::encodeReply(id,wave),"unaligned MPEG frame count rejected");
    std::cout << "PASS decode-only request and strict owned MP3 waveform reply\n";
}
