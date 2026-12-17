#pragma once
// Transport policy only; no spawn, path lookup, signal recipient, or app wiring.
#include "core/rack/mp3_preview_worker_wire.hpp"
#include <algorithm>
#include <chrono>
#include <stop_token>

namespace voxgleam::rack::mp3_worker::supervisor {
enum class Flow { progress, pending, eof, broken };
struct Move { Flow flow; std::size_t count=0; };
enum class Child { running, successReaped, failureReaped, noOwnership, unknown };
enum class Outcome { ok, cancelled, deadline, badRequest, badReply, transport, child };
struct Result { Outcome outcome; std::optional<Wave> wave{}; };

// Single caller owns an already-authorized local child and its pipe pair.
// Every supplied operation is nonthrowing and nonblocking except waitUntil,
// which must return no later than its given monotonic instant (or promptly on
// stop). write must suppress SIGPIPE locally without changing global policy.
// observe must reap a finished child exactly once and never report successful
// reaping without exclusive ownership. cleanup is called once for every
// path that did not observe retirement/loss of ownership. The platform
// adapter must reconcile ownership before signalling, and either positively
// reap or transfer unresolved ownership to a dedicated reaper; it must not
// signal an unconfirmed/reused identity or block this caller without bound.
template<class Transport>
[[nodiscard]] Result transact(Transport& io,const Request& header,
        std::span<const std::uint8_t> immutable, Media expected,
        std::chrono::steady_clock::time_point limit, std::stop_token stop={}) noexcept {
    struct Scope {
        Transport& p;
        bool retired{};
        ~Scope() { if(!retired) p.cleanup(); }
    } owner{io};
    const auto req=decodeRequest(header);
    if(!req || immutable.size()!=req->bytes) return {Outcome::badRequest};
    Reply reply{};
    std::uint8_t extra{};
    std::size_t sent{},received{};
    bool inputClosed{},eof{},exited{};
    for(;;) {
        if(stop.stop_requested()) return {Outcome::cancelled};
        if(io.now()>=limit) return {Outcome::deadline};
        const auto size=header.size()+immutable.size();
        bool progressed=false;
        if(!inputClosed) {
            if(sent==size) {
                if(!io.closeInput()) return {Outcome::transport};
                inputClosed=progressed=true;
            } else {
                const auto src=sent<header.size() ? std::span<const std::uint8_t>(header).subspan(sent)
                                                  : immutable.subspan(sent-header.size());
                const auto x=io.write(src);
                if(x.flow==Flow::progress && x.count>0 && x.count<=src.size()) {
                    sent+=x.count;
                    progressed=true;
                }
                else if(x.flow!=Flow::pending || x.count) return {Outcome::transport};
            }
        }
        if(!eof) {
            const bool full=received==reply.size();
            auto dst=full?std::span<std::uint8_t>(&extra,1):std::span<std::uint8_t>(reply).subspan(received);
            const auto x=io.read(dst);
            if(x.flow==Flow::eof && !x.count) {
                eof=progressed=true;
                if(!full) return {Outcome::badReply};
            } else if(x.flow==Flow::progress && x.count>0 && x.count<=dst.size()) {
                if(full) return {Outcome::badReply};
                received+=x.count;
                progressed=true;
            } else if(x.flow!=Flow::pending || x.count) return {Outcome::transport};
        }
        if(!exited) switch(io.observe()) {
            case Child::successReaped: owner.retired=exited=progressed=true; break;
            case Child::noOwnership:
            case Child::failureReaped: owner.retired=true; return {Outcome::child};
            case Child::unknown: return {Outcome::child};
            case Child::running: break;
        }
        if(exited && !inputClosed) return {Outcome::child};
        if(exited && eof) {
            const auto wave=decodeReply(reply,req->id,expected);
            if(stop.stop_requested()) return {Outcome::cancelled};
            if(io.now()>=limit) return {Outcome::deadline};
            return wave?Result{Outcome::ok,wave}:Result{Outcome::badReply};
        }
        // Keep the top-of-loop cancellation/deadline check even during progress.
        if(progressed) continue;
        using namespace std::chrono_literals;
        io.waitUntil(std::min(limit,io.now()+2ms),stop);
    }
}
}
