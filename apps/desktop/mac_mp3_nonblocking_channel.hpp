#pragma once
// Local Unix socket adapter only. No launch, process identity, or child ownership.
#if defined(__APPLE__)
#include "core/rack/mp3_preview_supervision.hpp"
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <utility>

namespace voxgleam::desktop::mac_mp3_channel {
namespace policy = rack::mp3_worker::supervisor;
class Channel final {
public:
    // Takes ownership even on validation failure. Requires an already connected,
    // exclusively owned, blocking-or-nonblocking AF_UNIX stream endpoint.
    explicit Channel(int fd) noexcept : fd_(fd) {
        sockaddr_storage peer{};
        socklen_t peerSize=sizeof(peer), typeSize=sizeof(int);
        int type{}, yes=1;
        const int status=::fcntl(fd_,F_GETFL), descriptor=::fcntl(fd_,F_GETFD);
        if (status<0 || descriptor<0 ||
            ::getsockopt(fd_,SOL_SOCKET,SO_TYPE,&type,&typeSize)!=0 || type!=SOCK_STREAM ||
            ::getpeername(fd_,reinterpret_cast<sockaddr*>(&peer),&peerSize)!=0 || peer.ss_family!=AF_UNIX ||
            ::setsockopt(fd_,SOL_SOCKET,SO_NOSIGPIPE,&yes,sizeof(yes))!=0 ||
            ::fcntl(fd_,F_SETFD,descriptor|FD_CLOEXEC)!=0 ||
            ::fcntl(fd_,F_SETFL,status|O_NONBLOCK)!=0) reset();
    }
    ~Channel() { reset(); }
    Channel(const Channel&)=delete;
    Channel& operator=(const Channel&)=delete;
    [[nodiscard]] explicit operator bool() const noexcept { return fd_>=0; }
    [[nodiscard]] auto now() const noexcept { return std::chrono::steady_clock::now(); }

    policy::Move write(std::span<const std::uint8_t> bytes) noexcept {
        wantWrite_=false;
        if (fd_<0 || inputClosed_ || bytes.empty()) return {policy::Flow::broken};
        const auto count=::send(fd_,bytes.data(),bytes.size(),0);
        if (count>0) return {policy::Flow::progress,static_cast<std::size_t>(count)};
        if (count<0 && (errno==EAGAIN || errno==EWOULDBLOCK || errno==EINTR)) {
            wantWrite_=true; return {policy::Flow::pending};
        }
        return {policy::Flow::broken};
    }
    policy::Move read(std::span<std::uint8_t> bytes) noexcept {
        wantRead_=false;
        if (fd_<0 || bytes.empty()) return {policy::Flow::broken};
        const auto count=::recv(fd_,bytes.data(),bytes.size(),0);
        if (count>0) return {policy::Flow::progress,static_cast<std::size_t>(count)};
        if (count==0) return {policy::Flow::eof};
        if (errno==EAGAIN || errno==EWOULDBLOCK || errno==EINTR) {
            wantRead_=true; return {policy::Flow::pending};
        }
        return {policy::Flow::broken};
    }
    bool closeInput() noexcept {
        if (fd_<0 || inputClosed_ || ::shutdown(fd_,SHUT_WR)!=0) return false;
        inputClosed_=true; wantWrite_=false; return true;
    }
    // Round down poll's millisecond timeout; <1 ms returns to the supervisor.
    // Stop-to-observation latency is at most the 1 ms poll quantum plus OS scheduling.
    void waitUntil(std::chrono::steady_clock::time_point limit,std::stop_token stop) noexcept {
        using namespace std::chrono_literals;
        while (!stop.stop_requested()) {
            const auto remain=std::chrono::duration_cast<std::chrono::milliseconds>(limit-now());
            if (remain<1ms) return;
            const auto events=static_cast<short>((wantRead_?POLLIN:0)|(wantWrite_?POLLOUT:0));
            pollfd p{fd_,events,0};
            const int result=::poll(events&&fd_>=0?&p:nullptr,events&&fd_>=0?1:0,1);
            if (result>0 || (result<0 && errno!=EINTR)) return;
        }
    }
private:
    void reset() noexcept { if(fd_>=0) ::close(std::exchange(fd_,-1)); }
    int fd_;
    bool wantRead_{},wantWrite_{},inputClosed_{};
};
}
#endif
