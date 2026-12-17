#include "apps/desktop/apple_mp3_worker_decode.hpp"
#include <cstdio>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace adapter=voxgleam::desktop::apple_mp3_worker;
namespace wire=voxgleam::rack::mp3_worker;

void require(bool ok,const char* what) { if(!ok) throw std::runtime_error(what); }
std::vector<std::uint8_t> bytes(const char* path) {
    std::ifstream in(path,std::ios::binary);
    require(bool(in),"missing fixture");
    return {std::istreambuf_iterator<char>(in),std::istreambuf_iterator<char>{}};
}
int main(int argc,char**) try {
    require(argc==1,"fixed synthetic inputs only");
    constexpr std::uint64_t id=0x1234567abcULL;
    for(const auto& [path,media]:{
        std::pair{"input/mono-cbr.mp3",wire::Media{44100,1,24192}},
        std::pair{"input/stereo-vbr.mp3",wire::Media{48000,2,25344}}}) {
        const auto input=bytes(path);
        const auto request=wire::encodeRequest({id,static_cast<std::uint32_t>(input.size())});
        require(bool(request),"request encoding");
        const auto packet=adapter::decode(*request,input);
        require(bool(packet),"native decode");
        const auto wave=wire::decodeReply(*packet,id,media);
        require(bool(wave) && !wire::decodeReply(*packet,id+1,media),"missing or stale waveform");
        bool signal=false,distinct=false;
        for(std::size_t i=0;i<wave->left.size();++i) {
            const auto& l=wave->left[i]; const auto& r=wave->right[i];
            signal|=(l.high-l.low)>0.01f;
            distinct|=l.low!=r.low || l.high!=r.high;
        }
        require(signal && distinct==(media.channels==2),"incorrect waveform channels");
        require(!adapter::decode(*request,std::span(input).first(input.size()-1)),"short body accepted");
        auto flags=*request;
        flags.back()=1;
        require(!adapter::decode(flags,input),"unknown request flags accepted");
        std::stop_source stop;
        stop.request_stop();
        require(!adapter::decode(*request,input,stop.get_token()),"pre-cancel ignored");
    }
    const auto bad=bytes("input/wrong-magic.mp3");
    const auto request=wire::encodeRequest({id,static_cast<std::uint32_t>(bad.size())});
    require(bool(request) && !adapter::decode(*request,bad),"wrong-signature bytes accepted");
    std::puts("PASS Apple mono/stereo decode from exact memory into bounded worker reply");
    std::puts("PASS wrong flags, wrong signature, short body, stale reply and pre-cancel");
    return 0;
} catch(const std::exception& e) {
    std::fprintf(stderr,"FAIL %s\n",e.what());
    return 1;
}
