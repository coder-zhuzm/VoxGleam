// Developer-only one-shot endpoint. The future parent owns deadlines and reaping.
#include "apps/desktop/apple_mp3_worker_decode.hpp"
#include <cerrno>
#include <cstdint>
#include <span>
#include <unistd.h>
#include <vector>
namespace codec=voxgleam::desktop::apple_mp3_worker;
namespace wire=codec::protocol;
namespace {
bool transfer(int fd,std::span<std::uint8_t> bytes) {
    while (!bytes.empty()) {
        const auto n=::read(fd,bytes.data(),bytes.size());
        if(n<0 && errno==EINTR) continue;
        if(n<=0) return false;
        bytes=bytes.subspan(static_cast<std::size_t>(n));
    }
    return true;
}
bool endOfInput() {
    std::uint8_t extra{};
    for(;;) {
        const auto n=::read(STDIN_FILENO,&extra,1);
        if(n<0 && errno==EINTR) continue;
        return n==0;
    }
}
bool send(std::span<const std::uint8_t> bytes) {
    while (!bytes.empty()) {
        const auto n=::write(STDOUT_FILENO,bytes.data(),bytes.size());
        if(n<0 && errno==EINTR) continue;
        if(n<=0) return false;
        bytes=bytes.subspan(static_cast<std::size_t>(n));
    }
    return true;
}
}
int main(int argc,char**) try {
    if(argc!=1) return 2;
    wire::Request packet{};
    if(!transfer(STDIN_FILENO,packet)) return 3;
    const auto job=wire::decodeRequest(packet);
    if(!job) return 3;
    std::vector<std::uint8_t> payload(job->bytes);
    if(!transfer(STDIN_FILENO,payload) || !endOfInput()) return 3;
    const auto reply=codec::decode(packet,payload);
    if(!reply) return 4;
    return send(*reply)?0:5;
} catch(...) { return 6; }
