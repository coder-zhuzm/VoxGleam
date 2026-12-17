#include "tests/desktop/vg_mp3_waveform_wire.hpp"
#include <cstdio>
#include <cstdlib>

namespace w=vg::mp3wire;
void check(bool passed,const char* label) {
    if (!passed) { std::fprintf(stderr,"FAIL %s\n",label); std::exit(1); }
}
int main() {
    const auto req=w::request({42,8777,w::Mode::decode});
    const auto parsed=w::readRequest(req);
    check(parsed && parsed->ticket==42 && parsed->bytes==8777 && parsed->mode==w::Mode::decode,"bounded request");
    check(!w::readRequest(w::request({0,8777,w::Mode::decode})) &&
          !w::readRequest(w::request({42,11,w::Mode::decode})) &&
          !w::readRequest(w::request({42,w::maxSnapshotBytes+1,w::Mode::decode})) &&
          !w::readRequest(std::span(req).first(req.size()-1)),"invalid request length or identity");
    auto badReq=req;
    w::put(badReq,20,3,4);
    check(!w::readRequest(badReq),"unknown request mode");

    constexpr w::Media stereo{48000,2,25344};
    w::Wave known{stereo};
    known.left[10]={-.25f,.3f}; known.right[10]={-.5f,.21f};
    const auto reply=w::encode(42,known);
    const auto decoded=w::decode(reply,42,stereo);
    check(decoded && decoded->media==stereo && decoded->left[10].high==.3f && decoded->right[10].low==-.5f,
        "bounded exact stereo waveform");
    check(!w::decode(reply,41,stereo) && !w::decode(reply,0,stereo) &&
          !w::decode(std::span(reply).first(reply.size()-1),42,stereo),"old ticket and truncated reply");
    std::array<std::uint8_t,w::replyBytes+1> extra{};
    std::copy(reply.begin(),reply.end(),extra.begin());
    check(!w::decode(extra,42,stereo),"trailing byte");
    auto altered=reply;
    w::put(altered,4,99,4);
    check(!w::decode(altered,42,stereo),"wrong version");
    altered=reply; w::put(altered,28,w::bins+1,4);
    check(!w::decode(altered,42,stereo),"fake point count");
    check(!w::decode(reply,42,{44100,2,25344}) && !w::decode(reply,42,{48000,2,25343}),"changed media or invalid duration");
    for (const auto sample : {std::numeric_limits<float>::quiet_NaN(),
                              std::numeric_limits<float>::infinity(),.2f,-1.1f}) {
        altered=reply; w::put(altered,w::headerBytes,std::bit_cast<std::uint32_t>(sample),4);
        check(!w::decode(altered,42,stereo),"bad minimum");
    }
    constexpr w::Media mono{44100,1,24192};
    auto invariant=w::Wave{mono};
    invariant.left[0]={-.4f,.4f};
    check(!w::decode(w::encode(42,invariant),42,mono),"mono cannot claim a second waveform");
    invariant.right=invariant.left;
    check(w::decode(w::encode(42,invariant),42,mono).has_value(),"valid repeated mono");
    std::puts("PASS MP3 developer wire: exact bounded accept; stale, short, extra, invalid dimensions/envelopes rejected");
}
