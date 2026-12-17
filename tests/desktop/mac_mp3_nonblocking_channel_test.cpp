#include "apps/desktop/mac_mp3_nonblocking_channel.hpp"
#include <array>
#include <cassert>
#include <csignal>
#include <cstdio>

namespace native=voxgleam::desktop::mac_mp3_channel;
using Flow=native::policy::Flow;
using namespace std::chrono_literals;
int main() {
    int pair[2]{};
    assert(::socketpair(AF_UNIX,SOCK_STREAM,0,pair)==0);
    native::Channel front(pair[0]),back(pair[1]);
    assert(front && back);
    std::array<std::uint8_t,4> buf{1,2,3,4},recv{};
    assert(front.read(recv).flow==Flow::pending);
    front.waitUntil(front.now()+2ms,{});
    std::stop_source cancelled; cancelled.request_stop();
    front.waitUntil(front.now()+20s,cancelled.get_token());
    assert(front.write(buf).count==buf.size());
    assert(front.closeInput());
    assert(front.write(buf).flow==Flow::broken);
    assert(back.read(recv).count==recv.size() && buf==recv);
    assert(back.read(recv).flow==Flow::eof);
    assert(back.write(buf).count==buf.size());
    assert(back.closeInput());
    assert(front.read(recv).count==recv.size() && recv==buf);
    assert(front.read(recv).flow==Flow::eof);

    int broken[2]{};
    assert(::socketpair(AF_UNIX,SOCK_STREAM,0,broken)==0);
    native::Channel writer(broken[0]);
    assert(writer);
    struct sigaction before{},after{};
    assert(::sigaction(SIGPIPE,nullptr,&before)==0);
    assert(::close(broken[1])==0);
    assert(writer.write(buf).flow==Flow::broken);
    assert(::sigaction(SIGPIPE,nullptr,&after)==0);
    assert(before.sa_handler==after.sa_handler && before.sa_flags==after.sa_flags);
    std::puts("PASS local channel nonblocking read, half-close, EOF, cancellation and per-endpoint SIGPIPE");
}
