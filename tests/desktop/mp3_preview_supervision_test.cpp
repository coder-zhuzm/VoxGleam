#include "core/rack/mp3_preview_supervision.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
namespace w=voxgleam::rack::mp3_worker;
namespace s=w::supervisor;
using namespace std::chrono_literals;
void check(bool ok){if(!ok) std::abort();}
struct Fake {
    using Clock=std::chrono::steady_clock;
    Clock::time_point time{};
    w::Reply reply{};
    std::size_t cursor{},bytes{},replyLimit=w::replySize;
    bool tail{},closed{},hang{},lose{},crash{},unknown{};
    int cleans{}, polls{};
    Clock::time_point now() const noexcept{return time;}
    void waitUntil(Clock::time_point at,std::stop_token) noexcept{time=at;}
    s::Move write(std::span<const std::uint8_t> in) noexcept{
        const auto n=std::min<std::size_t>(in.size(),5);bytes+=n;
        return {s::Flow::progress,n};
    }
    bool closeInput() noexcept{closed=true;return true;}
    s::Move read(std::span<std::uint8_t> out) noexcept{
        if(!closed || hang) return {s::Flow::pending};
        if(cursor==replyLimit) {
            if(tail){out[0]=0;return {s::Flow::progress,1};}
            return {s::Flow::eof};
        }
        const auto n=std::min<std::size_t>({out.size(),29,replyLimit-cursor});
        std::copy_n(reply.begin()+cursor,n,out.begin());cursor+=n;
        return {s::Flow::progress,n};
    }
    s::Child observe() noexcept{
        ++polls;
        if(lose)return s::Child::noOwnership;
        if(crash)return s::Child::failureReaped;
        if(unknown)return s::Child::unknown;
        return closed&&!hang&&cursor==reply.size()?s::Child::successReaped:s::Child::running;
    }
    void cleanup() noexcept{++cleans;}
};
int main(){
    const w::Media media{48000,2,2304};
    const auto req=*w::encodeRequest({9,12});
    const auto encoded=*w::encodeReply(9,{media});
    std::array<std::uint8_t,12> payload{};
    auto run=[&](Fake& f,std::stop_token stop={}){
        return s::transact(f,req,payload,media,Fake::Clock::time_point{}+3s,stop);
    };
    Fake good;good.reply=encoded;
    check(run(good).outcome==s::Outcome::ok && good.bytes==req.size()+payload.size() && !good.cleans);
    Fake tail;tail.reply=encoded;tail.tail=true;
    check(run(tail).outcome==s::Outcome::badReply && !tail.cleans);
    Fake partial; partial.reply=encoded; partial.replyLimit=w::replySize-1;
    check(run(partial).outcome==s::Outcome::badReply && partial.cleans==1);
    Fake bad; const w::Request zero{};
    check(s::transact(bad,zero,payload,media,Fake::Clock::time_point{}+3s).outcome==s::Outcome::badRequest
          && !bad.bytes && bad.cleans==1);
    Fake stale;stale.reply=*w::encodeReply(8,{media});
    check(run(stale).outcome==s::Outcome::badReply && !stale.cleans);
    Fake hang;hang.hang=true;
    check(run(hang).outcome==s::Outcome::deadline && hang.now()==Fake::Clock::time_point{}+3s && hang.cleans==1);
    Fake cancel;std::stop_source source;source.request_stop();
    check(run(cancel,source.get_token()).outcome==s::Outcome::cancelled && !cancel.bytes && cancel.cleans==1);
    Fake lose;lose.lose=true;check(run(lose).outcome==s::Outcome::child && !lose.cleans);
    Fake crash;crash.crash=true;check(run(crash).outcome==s::Outcome::child && !crash.cleans);
    Fake unknown;unknown.unknown=true;check(run(unknown).outcome==s::Outcome::child && unknown.cleans==1);
    std::puts("PASS capped reply, absolute deadline, cancellation and exclusive cleanup policy");
}
