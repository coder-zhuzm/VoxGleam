// Optional Win/macOS/Linux transport, compiled only when explicitly selected.
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <windows.h>
#include <bcrypt.h>
#elif defined(__APPLE__) || defined(__linux__)
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <Security/SecRandom.h>
#else
#include <sys/random.h>
#endif
#else
#error "The D7 native adapter supports only Windows, macOS, or Linux"
#endif

#include "apps/suggestion-loopback/native_transport.hpp"

#include <array>
#include <cerrno>
#include <cstring>
#include <limits>
#include <utility>

namespace voxgleam::recommend::loopback {

bool systemEphemeralKey(MutableKey key) noexcept {
#if defined(_WIN32)
    const bool ok=::BCryptGenRandom(nullptr,reinterpret_cast<PUCHAR>(key.data()),
                                   static_cast<ULONG>(key.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)==0;
#elif defined(__APPLE__)
    const bool ok=::SecRandomCopyBytes(kSecRandomDefault,key.size(),key.data())==0;
#else
    // If the kernel source is not ready/available, refuse rather than wait on
    // the owner executor, substitute a weak generator or reread a partial key.
    const auto got=::getrandom(key.data(),key.size(),GRND_NONBLOCK);
    const bool ok=got==static_cast<ssize_t>(key.size());
#endif
    if (!ok) lifetime_detail::wipe(key.data(),key.size());
    return ok;
}

namespace {

#if defined(_WIN32)
using Socket=SOCKET;
using SockLen=int;
constexpr Socket invalid=INVALID_SOCKET;
#else
using Socket=int;
using SockLen=socklen_t;
constexpr Socket invalid=-1;
#endif

void closeSocket(Socket& owned) noexcept {
    const auto s=std::exchange(owned,invalid);
    if (s==invalid) return;
#if defined(_WIN32)
    (void)::closesocket(s);
#else
    (void)::close(s);
#endif
}

[[nodiscard]] bool nonblockingAndPrivate(Socket s,bool peer=false) noexcept {
#if defined(_WIN32)
    (void)peer;
    u_long mode=1;
    return ::SetHandleInformation(reinterpret_cast<HANDLE>(s),HANDLE_FLAG_INHERIT,0)!=0 &&
           ::ioctlsocket(s,FIONBIO,&mode)==0;
#else
    const auto fdFlags=::fcntl(s,F_GETFD,0);
    if (fdFlags<0 || ::fcntl(s,F_SETFD,fdFlags|FD_CLOEXEC)<0) return false;
    const auto flags=::fcntl(s,F_GETFL,0);
    if (flags<0 || ::fcntl(s,F_SETFL,flags|O_NONBLOCK)<0) return false;
#if defined(__APPLE__)
    if (peer) {
        const int yes=1;
        if (::setsockopt(s,SOL_SOCKET,SO_NOSIGPIPE,&yes,sizeof(yes))!=0) return false;
    }
#else
    (void)peer;
#endif
    return true;
#endif
}

[[nodiscard]] Endpoint endpoint(Socket s,bool peer) noexcept {
    sockaddr_storage storage{};
    auto length=static_cast<SockLen>(sizeof(storage));
    auto* raw=reinterpret_cast<sockaddr*>(&storage);
    const int checked=peer ? ::getpeername(s,raw,&length) : ::getsockname(s,raw,&length);
    if (checked!=0 || length!=static_cast<SockLen>(sizeof(sockaddr_in)) ||
        storage.ss_family!=AF_INET) return {};
    sockaddr_in address{};
    std::memcpy(&address,&storage,sizeof(address));
    Endpoint result{Family::ipv4,{},static_cast<std::uint16_t>(ntohs(address.sin_port))};
    static_assert(sizeof(address.sin_addr.s_addr)==4);
    std::memcpy(result.address.data(),&address.sin_addr.s_addr,result.address.size());
    return result;
}

[[nodiscard]] bool wouldWait() noexcept {
#if defined(_WIN32)
    const int why=::WSAGetLastError();
    return why==WSAEWOULDBLOCK || why==WSAEINTR;
#else
    return errno==EAGAIN || errno==EWOULDBLOCK || errno==EINTR;
#endif
}

} // namespace

struct NativeTransport::Impl {
    Socket listener{invalid},peer{invalid};
    SocketId listenerId{},peerId{},sequence{};
    std::uint16_t port{};
#if defined(_WIN32)
    bool winsock{};
#endif

    [[nodiscard]] SocketId next() noexcept {
        if (sequence==(std::numeric_limits<SocketId>::max)()) return 0;
        return ++sequence;
    }
    void closePeer() noexcept {
        peerId=0;
        closeSocket(peer);
    }
    void closeListener() noexcept {
        closePeer();
        listenerId=0;
        port=0;
        closeSocket(listener);
#if defined(_WIN32)
        if (std::exchange(winsock,false)) (void)::WSACleanup();
#endif
    }
};

NativeTransport::NativeTransport() : impl_(std::make_unique<Impl>()) {}
NativeTransport::~NativeTransport() { impl_->closeListener(); }

std::optional<ListenerEvidence> NativeTransport::bindDedicatedLoopback() noexcept {
    auto& io=*impl_;
    if (io.listener!=invalid) return std::nullopt;
#if defined(_WIN32)
    WSADATA ws{};
    if (::WSAStartup(MAKEWORD(2,2),&ws)!=0) return std::nullopt;
    io.winsock=true;
    if (ws.wVersion!=MAKEWORD(2,2)) { io.closeListener(); return std::nullopt; }
    io.listener=::WSASocketW(AF_INET,SOCK_STREAM,IPPROTO_TCP,nullptr,0,WSA_FLAG_NO_HANDLE_INHERIT);
#elif defined(__linux__)
    io.listener=::socket(AF_INET,SOCK_STREAM|SOCK_CLOEXEC|SOCK_NONBLOCK,IPPROTO_TCP);
#else
    io.listener=::socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
#endif
    if (io.listener==invalid || !nonblockingAndPrivate(io.listener)) {
        io.closeListener();
        return std::nullopt;
    }
#if defined(_WIN32)
    const int exclusive=1;
    if (::setsockopt(io.listener,SOL_SOCKET,SO_EXCLUSIVEADDRUSE,
                     reinterpret_cast<const char*>(&exclusive),static_cast<int>(sizeof(exclusive)))!=0) {
        io.closeListener();
        return std::nullopt;
    }
#endif
    sockaddr_in requested{};
#if defined(__APPLE__)
    requested.sin_len=static_cast<decltype(requested.sin_len)>(sizeof(requested));
#endif
    requested.sin_family=AF_INET;
    requested.sin_port=htons(0); // Never accepts a configured external address or port.
    requested.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    if (::bind(io.listener,reinterpret_cast<const sockaddr*>(&requested),static_cast<SockLen>(sizeof(requested)))!=0) {
        io.closeListener();
        return std::nullopt;
    }
    const auto bound=endpoint(io.listener,false);
    if (!detail::exactLoopback(bound) || ::listen(io.listener,1)!=0) {
        io.closeListener();
        return std::nullopt;
    }
    io.listenerId=io.next();
    if (!io.listenerId) { io.closeListener(); return std::nullopt; }
    io.port=bound.port;
    return ListenerEvidence{io.listenerId,bound};
}

std::optional<PeerTicket> NativeTransport::acceptOne(SessionOwner& owner,SessionTicket origin,
                                                    Time now) noexcept {
    auto& io=*impl_;
    if (!owner.isCurrent(origin)) return std::nullopt;
    owner.advance(now);
    if (!owner.isCurrent(origin)) return std::nullopt;
    if (io.listener==invalid || io.peer!=invalid || origin.listener!=io.listenerId ||
        origin.port!=io.port || !origin.generation) return std::nullopt;
    // The only accepted descriptors are descendants of the exact private
    // socket; the following facts come from the child's socket, not HTTP.
#if defined(__linux__)
    io.peer=::accept4(io.listener,nullptr,nullptr,SOCK_CLOEXEC|SOCK_NONBLOCK);
#else
    io.peer=::accept(io.listener,nullptr,nullptr);
#endif
    if (io.peer==invalid) return std::nullopt; // Nothing accepted; the owner/timer remains in charge.
    if (!nonblockingAndPrivate(io.peer,true)) { io.closePeer(); return std::nullopt; }
    const AcceptedSocket facts{endpoint(io.peer,false),endpoint(io.peer,true)};
    if (!detail::exactLoopback(facts.local) || !detail::exactLoopback(facts.peer) ||
        facts.local.port!=io.port) { io.closePeer(); return std::nullopt; }
    io.peerId=io.next();
    if (!io.peerId) { io.closePeer(); return std::nullopt; }
    return owner.accept(origin,PeerEvidence{io.peerId,io.listenerId,facts},now);
}

Intake NativeTransport::readOne(SessionOwner& owner,PeerTicket event,Time now) noexcept {
    auto& io=*impl_;
    // Apply current deadlines before pulling any bytes from the descriptor.
    // A stale callback cannot advance the new owner or consume a reused fd.
    if (!owner.isCurrent(event) || io.peer==invalid || event.connection!=io.peerId ||
        event.session.listener!=io.listenerId) return {};
    owner.advance(now);
    if (!owner.isCurrent(event) || io.peer==invalid || event.connection!=io.peerId ||
        event.session.listener!=io.listenerId) return {Progress::closed,0};
    std::array<char,maxFrameBytes+1> bytes{};
    const auto count=::recv(io.peer,bytes.data(),static_cast<int>(bytes.size()),0);
    if (count<0) {
        if (wouldWait()) return {}; // No new parser progress; keep the previous intake hint.
        owner.abandon(event);
        return {Progress::closed,0};
    }
    const auto input=std::string_view(bytes.data(),static_cast<std::size_t>(count));
    const auto observed=owner.receive(event,input,count==0?ReadState::finalBytes:ReadState::moreMayArrive,now);
    lifetime_detail::wipe(bytes.data(),input.size());
    return observed;
}

void NativeTransport::closeListener(SocketId listener) noexcept {
    if (listener && listener==impl_->listenerId) impl_->closeListener();
}
void NativeTransport::closePeer(SocketId peer) noexcept {
    if (peer && peer==impl_->peerId) impl_->closePeer();
}
bool NativeTransport::tryWrite(SocketId peer,std::string_view reply) noexcept {
    auto& io=*impl_;
    if (io.peer==invalid || !peer || peer!=io.peerId || reply.empty() || reply.size()>4608) return false;
#if defined(__linux__)
    constexpr int flags=MSG_NOSIGNAL;
#else
    constexpr int flags=0;
#endif
    // Never preserve a partial send for a later tick (which could be stale).
    const auto sent=::send(io.peer,reply.data(),static_cast<int>(reply.size()),flags);
    return sent>=0 && static_cast<std::size_t>(sent)==reply.size();
}

} // namespace voxgleam::recommend::loopback
