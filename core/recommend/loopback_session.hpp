#pragma once
// Owner-side standalone lifetime, not a listener executable. All callbacks run
// serially on a trusted owner executor and do not re-enter this object.
#include "core/recommend/loopback_preview.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace voxgleam::recommend::loopback {

using SocketId=std::uint64_t; // Adapter-owned, nonzero, never reused in its lifetime; not an OS fd.
using Time=std::chrono::steady_clock::time_point;
using MutableKey=std::span<std::uint8_t,keyBytes>;
using KeyView=std::span<const std::uint8_t,keyBytes>;
using Entropy=bool(*)(MutableKey) noexcept;

struct ListenerEvidence { SocketId handle{}; Endpoint local; };
struct PeerEvidence { SocketId handle{},listener{}; AcceptedSocket socket; };

struct SessionTicket {
    std::uint64_t generation{};
    SocketId listener{};
    std::uint16_t port{};
    bool operator==(const SessionTicket&) const = default;
};
struct PeerTicket {
    SessionTicket session;
    SocketId connection{};
    bool operator==(const PeerTicket&) const = default;
};

class LocalTransport {
public:
    virtual ~LocalTransport()=default;
protected:
    friend class SessionOwner;
    // Binds ONLY AF_INET 127.0.0.1 port 0; inspect using native socket APIs,
    // then return its actual endpoint. Caller owns a returned nonzero handle.
    [[nodiscard]] virtual std::optional<ListenerEvidence> bindDedicatedLoopback() noexcept=0;
    virtual void closeListener(SocketId listener) noexcept=0;
    virtual void closePeer(SocketId connection) noexcept=0;
    // Synchronous bounded best effort. Never queue, block indefinitely, retain
    // the view, automatically attempt a second write or produce another reply.
    [[nodiscard]] virtual bool tryWrite(SocketId connection,std::string_view reply) noexcept=0;
};

class LocalGrantBroker {
public:
    virtual ~LocalGrantBroker()=default;
    [[nodiscard]] virtual bool readyForApprovedPeer() const noexcept=0;
    // Only an explicitly authorized local peer, over a trusted process-private
    // channel. If unavailable (including default), refuse. No disk, stdout,
    // browser/clipboard, shell args/env, logs, or user-project access.
    [[nodiscard]] virtual bool deliver(SessionTicket session,KeyView ephemeral) noexcept=0;
    virtual void revoke(SessionTicket session) noexcept=0;
};

enum class OptIn { absent, confirmedForThisLocalClient };
enum class Progress { ignored, waiting, ready, closed };
struct Intake {
    Progress progress{Progress::ignored};
    std::size_t moreBodyBytes{}; // Waiting + 0 means header, as in the sole preview parser.
};

namespace lifetime_detail {

template <typename Byte>
void wipe(Byte* begin,std::size_t count) noexcept {
    // Volatile stores scrub owner-controlled storage; not a guarantee about
    // kernel/network buffers, paging, process dumps or compiler temporaries.
    volatile Byte* bytes=begin;
    while (count!=0) { *bytes++=0; --count; }
}

inline std::string httpReply(const Reply& parsed) {
    constexpr std::size_t maxReplyBody=4096;
    if (parsed.body.size()>maxReplyBody) return {};
    std::string response;
    switch (parsed.status) {
        case Status::ok: response="HTTP/1.1 200 OK\r\n"; break;
        case Status::malformed: response="HTTP/1.1 400 Bad Request\r\n"; break;
        case Status::denied: response="HTTP/1.1 403 Forbidden\r\n"; break;
        case Status::tooLarge: response="HTTP/1.1 413 Content Too Large\r\n"; break;
        case Status::invalidSuggestion: response="HTTP/1.1 422 Unprocessable Content\r\n"; break;
        default: return {}; // Drop and AwaitBytes are internal, not HTTP statuses.
    }
    response.append("Content-Type: application/json\r\nCache-Control: no-store\r\n"
                    "X-Content-Type-Options: nosniff\r\nConnection: close\r\nContent-Length: ");
    response.append(std::to_string(parsed.body.size())).append("\r\n\r\n").append(parsed.body);
    return response;
}

} // namespace lifetime_detail

class SessionOwner final {
public:
    static constexpr auto sessionLimit=std::chrono::minutes(10);
    static constexpr auto connectionLimit=std::chrono::seconds(4);
    static constexpr auto idleLimit=std::chrono::seconds(1);
    static constexpr unsigned admissionsLimit=64;

    // Injected collaborators must outlive the owner. No operation is triggered
    // by construction. A GUI or local owner must explicitly ask to start.
    SessionOwner(LocalTransport& transport,LocalGrantBroker& broker,Entropy entropy) noexcept :
        transport_(transport),broker_(broker),entropy_(entropy) {}
    SessionOwner(const SessionOwner&)=delete;
    SessionOwner& operator=(const SessionOwner&)=delete;
    ~SessionOwner() { stop(); }

    [[nodiscard]] std::optional<SessionTicket> start(OptIn consent,Time now) noexcept {
        if (consent!=OptIn::confirmedForThisLocalClient || session_ || !entropy_ ||
            nextGeneration_==(std::numeric_limits<std::uint64_t>::max)() ||
            !broker_.readyForApprovedPeer()) return std::nullopt;
        const auto evidence=transport_.bindDedicatedLoopback();
        if (!evidence || !evidence->handle) return std::nullopt;
        if (!detail::exactLoopback(evidence->local)) {
            transport_.closeListener(evidence->handle);
            return std::nullopt;
        }
        session_=SessionTicket{++nextGeneration_,evidence->handle,evidence->local.port};
        started_=now;
        admissions_=0;
        if (!entropy_(MutableKey(key_)) || !detail::sessionHasKey(key_)) {
            stop(); // Also scrubs a partial RNG result.
            return std::nullopt;
        }
        grantAttempted_=true;
        if (!broker_.deliver(*session_,KeyView(key_))) {
            stop(); // Revoke even a handoff that did not acknowledge delivery.
            return std::nullopt;
        }
        active_=true;
        return session_;
    }

    void stop() noexcept {
        active_=false; // Invalidate tickets before touching injected collaborators.
        const auto session=std::exchange(session_,std::nullopt);
        const bool needsRevoke=std::exchange(grantAttempted_,false);
        lifetime_detail::wipe(key_.data(),key_.size());
        closePeer();
        if (session) {
            transport_.closeListener(session->listener);
            if (needsRevoke) broker_.revoke(*session);
        }
    }

    // The authenticated transport owner invokes this for timer/worker ticks.
    // Timeout at equality; a regressed monotonic clock fails closed.
    void advance(Time now) noexcept {
        if (active_ && expired(now,started_,sessionLimit)) { stop(); return; }
        if (peer_ && (expired(now,accepted_,connectionLimit) || expired(now,lastProgress_,idleLimit)))
            closePeer();
    }

    // Transport hands over exactly one fresh accepted socket, including the
    // socket endpoints from the OS and the issuing listener's unique cookie.
    // Even a rejected fresh handle is owned and closed here.
    [[nodiscard]] std::optional<PeerTicket> accept(SessionTicket event,PeerEvidence evidence,
                                                   Time now) noexcept {
        // A duplicate callback for the same owned handle is not a new socket.
        if (peer_ && evidence.handle==peer_->connection) return std::nullopt;
        if (!matches(event)) { rejectFreshPeer(evidence.handle); return std::nullopt; }
        advance(now);
        if (!matches(event) || peer_ || admissions_>=admissionsLimit || !evidence.handle ||
            evidence.handle==event.listener ||
            evidence.listener!=event.listener || !detail::exactLoopback(evidence.socket.local) ||
            !detail::exactLoopback(evidence.socket.peer) || evidence.socket.local.port!=event.port) {
            rejectFreshPeer(evidence.handle);
            return std::nullopt;
        }
        ++admissions_;
        peer_=PeerTicket{event,evidence.handle};
        socket_=evidence.socket;
        accepted_=lastProgress_=now;
        return peer_;
    }

    [[nodiscard]] Intake receive(PeerTicket event,std::string_view raw,ReadState state,Time now) noexcept {
        if (!matches(event)) return {};
        advance(now);
        if (!matches(event)) return {Progress::closed,0};
        if (pending_) {
            if (raw.empty()) return {Progress::ready,0};
            closePeer(); // If more bytes arrived before a pending reply, do not emit it.
            return {Progress::closed,0};
        }
        if (raw.size()>request_.size()-used_) { closePeer(); return {Progress::closed,0}; }
        if (!raw.empty()) {
            std::copy(raw.begin(),raw.end(),request_.data()+used_);
            used_+=raw.size();
            lastProgress_=now;
        }
        try {
            auto result=preview({Enable::explicitlyEnabledLocally,event.session.port,key_},socket_,
                                std::string_view(request_.data(),used_),state);
            if (result.status==Status::awaitBytes) return {Progress::waiting,result.bodyBytesNeeded};
            clearIngress();
            if (result.status!=Status::drop) {
                pending_.emplace(std::move(result));
                return {Progress::ready,0};
            }
        } catch (...) {
            // No raw buffer, allocation detail or exception text is exposed.
        }
        closePeer();
        return {Progress::closed,0};
    }

    // No returned wire bytes to queue after revocation. Recheck exact
    // generation/connection/time, emit at most once synchronously, and close.
    [[nodiscard]] bool flush(PeerTicket event,Time now) noexcept {
        if (!matches(event)) return false;
        advance(now);
        if (!matches(event) || !pending_) return false;
        bool complete=false;
        try {
            const auto reply=lifetime_detail::httpReply(*pending_);
            pending_.reset();
            if (!reply.empty()) complete=transport_.tryWrite(event.connection,reply);
        } catch (...) {
            // Close rather than replay after any formatting or write failure.
        }
        closePeer();
        return complete;
    }

    [[nodiscard]] bool isCurrent(SessionTicket event) const noexcept { return matches(event); }
    [[nodiscard]] bool isCurrent(PeerTicket event) const noexcept { return matches(event); }

    void abandon(PeerTicket event) noexcept {
        if (matches(event)) closePeer();
    }

private:
    [[nodiscard]] bool matches(const SessionTicket& t) const noexcept {
        return active_ && session_ && *session_==t;
    }
    [[nodiscard]] bool matches(const PeerTicket& t) const noexcept {
        return matches(t.session) && peer_ && *peer_==t;
    }
    template <typename Duration>
    static bool expired(Time now,Time since,Duration limit) noexcept {
        return now<since || now-since>=limit;
    }
    void rejectFreshPeer(SocketId id) noexcept {
        if (id) transport_.closePeer(id);
    }
    void clearIngress() noexcept {
        lifetime_detail::wipe(request_.data(),used_);
        used_=0;
    }
    void closePeer() noexcept {
        const auto peer=std::exchange(peer_,std::nullopt);
        pending_.reset();
        clearIngress();
        socket_={};
        if (peer) transport_.closePeer(peer->connection);
    }

    LocalTransport& transport_;
    LocalGrantBroker& broker_;
    Entropy entropy_{};
    std::array<std::uint8_t,keyBytes> key_{};
    std::array<char,maxFrameBytes> request_{};
    std::size_t used_{};
    std::optional<SessionTicket> session_;
    std::optional<PeerTicket> peer_;
    std::optional<Reply> pending_;
    AcceptedSocket socket_{};
    Time started_{},accepted_{},lastProgress_{};
    std::uint64_t nextGeneration_{};
    unsigned admissions_{};
    bool active_{},grantAttempted_{};
};

} // namespace voxgleam::recommend::loopback
