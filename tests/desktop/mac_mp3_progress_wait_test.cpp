#include "core/rack/mp3_preview_supervision.hpp"
#include <cstdlib>
#include <cstdio>

namespace w=voxgleam::rack::mp3_worker;
namespace s=w::supervisor;
using namespace std::chrono_literals;
void check(bool pass,const char* condition) {
    if(!pass) {
        std::fprintf(stderr,"FAIL %s\n",condition);
        std::abort();
    }
}
#define VG_CHECK(condition) check((condition),#condition)
struct Fixture {
    w::Reply reply;
    std::stop_source* stop{};
    std::chrono::steady_clock::time_point t{};
    std::size_t sent{}, received{};
    unsigned waits{}, cleanups{};
    bool closed{}, blocked{}, tick{};
    auto now() const noexcept { return t; }
    s::Move write(std::span<const std::uint8_t>) noexcept {
        if(blocked) return {s::Flow::pending};
        ++sent;
        if(tick) t+=1ms;
        if(stop) stop->request_stop();
        return {s::Flow::progress,1};
    }
    bool closeInput() noexcept { return closed=true; }
    s::Move read(std::span<std::uint8_t> out) noexcept {
        if(!closed) return {s::Flow::pending};
        if(received==reply.size()) return {s::Flow::eof};
        out[0]=reply[received++];
        return {s::Flow::progress,1};
    }
    s::Child observe() noexcept {
        return received==reply.size()?s::Child::successReaped:s::Child::running;
    }
    void cleanup() noexcept { ++cleanups; }
    void waitUntil(std::chrono::steady_clock::time_point end,std::stop_token) noexcept {
        ++waits;
        t=end;
    }
};
int main() {
    const std::array<std::uint8_t,12> body{};
    const auto header=*w::encodeRequest({29,body.size()});
    const w::Media media{48000,2,2304};
    const auto reply=*w::encodeReply(29,{media});
    Fixture active{reply};
    VG_CHECK(s::transact(active,header,body,media,active.now()+1ms).outcome==s::Outcome::ok);
    VG_CHECK(active.sent==header.size()+body.size()&&active.waits==0&&active.cleanups==0);
    Fixture idle{reply}; idle.blocked=true;
    VG_CHECK(s::transact(idle,header,body,media,idle.now()+5ms).outcome==s::Outcome::deadline);
    VG_CHECK(idle.waits==3&&idle.sent==0&&idle.cleanups==1);
    Fixture late{reply}; late.tick=true;
    VG_CHECK(s::transact(late,header,body,media,late.now()+2ms).outcome==s::Outcome::deadline);
    VG_CHECK(late.sent==2&&late.waits==0&&late.cleanups==1);
    std::stop_source stop;
    Fixture cancelled{reply,&stop};
    VG_CHECK(s::transact(cancelled,header,body,media,cancelled.now()+5ms,stop.get_token()).outcome==s::Outcome::cancelled);
    VG_CHECK(cancelled.sent==1&&cancelled.waits==0&&cancelled.cleanups==1);
    std::puts("PASS progress does not wait; idle, deadline and cancellation remain bounded");
}
