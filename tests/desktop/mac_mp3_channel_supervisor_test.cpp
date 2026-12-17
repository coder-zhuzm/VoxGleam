// Synthetic native composition only. No helper launch, PID, files or audio.
#include "apps/desktop/mac_mp3_nonblocking_channel.hpp"
#include <atomic>
#include <cstdlib>
#include <cstdio>
#include <thread>

namespace w=voxgleam::rack::mp3_worker;
namespace s=w::supervisor;
using Channel=voxgleam::desktop::mac_mp3_channel::Channel;
using namespace std::chrono_literals;
namespace {
void check(bool pass,const char* why){if(!pass){std::fprintf(stderr,"FAIL %s\n",why);std::abort();}}
struct Transport {
    Channel channel;
    std::atomic_bool& retired;
    unsigned cleanups{};
    auto now() const noexcept {return channel.now();}
    auto write(std::span<const std::uint8_t> source) noexcept {
        return channel.write(source.first(std::min<std::size_t>(source.size(),7)));
    }
    auto read(std::span<std::uint8_t> dest) noexcept {
        return channel.read(dest.first(std::min<std::size_t>(dest.size(),31)));
    }
    bool closeInput() noexcept {return channel.closeInput();}
    auto observe() noexcept {return retired.load()?s::Child::successReaped:s::Child::running;}
    void cleanup() noexcept {++cleanups;}
    void waitUntil(std::chrono::steady_clock::time_point limit,std::stop_token stop) noexcept {
        channel.waitUntil(limit,stop);
    }
};
enum class Case {normal,shortReply,hang,cancel};
void one(Case scenario) {
    int fds[2];
    check(::socketpair(AF_UNIX,SOCK_STREAM,0,fds)==0,"local socket pair");
    int yes=1;
    check(::setsockopt(fds[1],SOL_SOCKET,SO_NOSIGPIPE,&yes,sizeof(yes))==0,"peer no-signal writes");
    std::atomic_bool retired=false, exact=false;
    Transport transport{Channel(fds[0]),retired};
    check(static_cast<bool>(transport.channel),"valid native channel");
    const auto header=*w::encodeRequest({47,12});
    const std::array<std::uint8_t,12> body{1,2,3};
    const w::Media media{48000,2,2304};
    const auto reply=*w::encodeReply(47,{media});
    std::stop_source stop;
    std::jthread peer([&] {
        std::array<std::uint8_t,w::reqSize+12> buffer{};
        std::size_t count=0;
        while(count<buffer.size()){
            const auto n=::read(fds[1],buffer.data()+count,buffer.size()-count);
            if(n>0)count+=static_cast<std::size_t>(n);
            else if(n<0&&errno==EINTR)continue;
            else break;
        }
        std::uint8_t extra{};
        ssize_t end;
        do {end=::read(fds[1],&extra,1);}while(end<0&&errno==EINTR);
        exact=count==buffer.size()&&end==0&&std::equal(header.begin(),header.end(),buffer.begin())&&
            std::equal(body.begin(),body.end(),buffer.begin()+w::reqSize);
        if(scenario==Case::normal||scenario==Case::shortReply){
            const auto length=reply.size()-(scenario==Case::shortReply?1:0);
            for(std::size_t off=0;off<length;){
                const auto n=::write(fds[1],reply.data()+off,std::min<std::size_t>(length-off,17));
                if(n>0)off+=static_cast<std::size_t>(n);
                else if(n<0&&errno==EINTR)continue;
                else break;
            }
            retired=true; // synthetic ownership observation, not a child wait
        } else if(scenario==Case::cancel) {
            stop.request_stop();
            std::this_thread::sleep_for(80ms); // keep EOF from racing cancellation
        } else {
            std::this_thread::sleep_for(600ms); // beyond caller's hard limit
        }
        ::close(fds[1]);
    });
    const auto limit=transport.now()+(scenario==Case::hang?400ms:2s);
    const auto result=s::transact(transport,header,body,media,limit,stop.get_token());
    if(!exact.load()) transport.closeInput();
    peer.join();
    const auto wanted=scenario==Case::normal?s::Outcome::ok:
        scenario==Case::shortReply?s::Outcome::badReply:
        scenario==Case::cancel?s::Outcome::cancelled:s::Outcome::deadline;
    check(exact&&result.outcome==wanted,"one complete wire request and expected outcome");
    check(result.wave.has_value()==(scenario==Case::normal),"only exact success yields waveform");
    check(scenario==Case::shortReply||transport.cleanups==(scenario==Case::normal?0u:1u),"cleanup boundary");
}
}
int main(){
    for(const auto scenario:{Case::normal,Case::shortReply,Case::hang,Case::cancel})one(scenario);
    std::puts("PASS Mac real local channel and supervisor: fragmented reply, short EOF, timeout, cancellation");
}
