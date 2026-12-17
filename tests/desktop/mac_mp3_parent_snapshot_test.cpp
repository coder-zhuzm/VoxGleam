#include "apps/desktop/mac_mp3_parent_snapshot.hpp"
#include "apps/desktop/apple_mp3_worker_decode.hpp"
#include <cstdlib>
#include <cstdio>
#include <stdexcept>

namespace mp=voxgleam::desktop::mp3_parent;
namespace fs=std::filesystem;
void need(bool ok,const char* what) { if(!ok) throw std::runtime_error(what); }
int main(int argc,char** argv) try {
    need(argc==2,"expected one private directory containing staged mono-cbr.mp3");
    const auto root=fs::canonical(argv[1]);
    const auto input=root/"mono-cbr.mp3";
    auto get=[&](std::uint64_t id,std::stop_token stop={}) {return mp::PickedSnapshot::prepare(input,id,stop);};
    auto encode=[](const mp::PickedSnapshot& in,std::uint64_t id) {
        const auto reply=mp::wire::encodeReply(id,mp::wire::Wave{in.expected()});
        need(reply.has_value(),"synthetic reply");
        return *reply;
    };
    auto first=get(257);
    need(first && first->expected().channels==1,"immutable mono source");
    const auto job=mp::wire::decodeRequest(first->packet());
    need(job && job->id==257 && job->bytes==first->bytes().size(),"request bounds");
    const auto decoded=voxgleam::desktop::apple_mp3_worker::decode(first->packet(),first->bytes());
    need(decoded.has_value(),"Apple decoded the same immutable parent snapshot");
    const auto& reply=*decoded;
    need(first->accept(reply,[]{return 257u;}).has_value(),"live exact result");
    need(!first->accept(reply,[]{return 257u;}),"replay");
    auto stale=get(258);
    need(!stale->accept(encode(*stale,258),[]{return 259u;}),"stale selection");
    auto wrong=get(259);
    need(!wrong->accept(encode(*wrong,258),[]{return 259u;}),"wrong child generation");
    std::stop_source cancel;
    auto canceled=get(260,cancel.get_token());
    cancel.request_stop();
    need(!canceled->accept(encode(*canceled,260),[]{return 260u;}),"late cancellation");
    need(!get(261,cancel.get_token()),"prevent pre-cancelled read");
    auto replaced=get(262);
    const auto moved=root/"former.mp3";
    fs::rename(input,moved);
    fs::copy_file(moved,input);
    need(!replaced->accept(encode(*replaced,262),[]{return 262u;}),"same-byte replaced source");
    std::puts("PASS parent captured and Apple decoded exact MP3 bytes, request, freshness, cancellation, substitution and one-shot receipt");
    return 0;
} catch(const std::exception& e) { std::fprintf(stderr,"FAIL %s\n",e.what()); return 1; }
