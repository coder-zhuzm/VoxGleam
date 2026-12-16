#pragma once
// Pure admission + preview for a future dedicated IPv4 loopback listener.
// This file neither opens sockets nor owns a Workbench or secret storage.
#include "core/recommend/suggestion_inspection.hpp"

#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace voxgleam::recommend::loopback {

inline constexpr std::string_view requestLine="POST /v1/suggestion/preview HTTP/1.1";
inline constexpr std::size_t keyBytes=32;
inline constexpr std::size_t maxHeaderBytes=768; // Includes request line and both terminating CRLFs.
inline constexpr std::size_t maxBodyBytes=suggestion_mcp::suggestionLimit;
inline constexpr std::size_t maxFrameBytes=maxHeaderBytes+maxBodyBytes;

enum class Family { unknown, ipv4, ipv6 };
struct Endpoint {
    Family family{};
    std::array<std::uint8_t,4> address{}; // Network byte order, unmodified. Not a forwarded address.
    std::uint16_t port{};                // Host byte order.
};
struct AcceptedSocket {
    Endpoint local, peer; // Trusted adapter: getsockname()/getpeername() on this accepted socket.
};

enum class Enable { off, explicitlyEnabledLocally };
struct LocalSession {
    Enable enable{Enable::off};        // Trusted owner state. Never filled from a request.
    std::uint16_t boundPort{};         // Actual port of this dedicated 127.0.0.1 listener.
    std::span<const std::uint8_t> key{}; // Borrowed 32-byte ephemeral CSPRNG output.
};

enum class ReadState { finalBytes, moreMayArrive };
enum class Status { awaitBytes=-1, drop=0, ok=200, malformed=400, denied=403, tooLarge=413,
                    invalidSuggestion=422 };
struct Reply {
    Status status{Status::drop};
    std::string body; // Fixed error or neutral diff. No header/request/token/raw-input echo.
    std::size_t bodyBytesNeeded{}; // Only for awaitBytes: zero means still reading headers.
};

namespace detail {

inline bool exactLoopback(Endpoint ep) noexcept {
    return ep.family==Family::ipv4 && ep.address==std::array<std::uint8_t,4>{127,0,0,1} && ep.port!=0;
}

inline bool sessionHasKey(std::span<const std::uint8_t> key) noexcept {
    if (key.size()!=keyBytes) return false;
    unsigned nonzero=0;
    for (const auto byte:key) nonzero |= byte;
    return nonzero!=0; // Refuse unprovisioned zero-initialized buffers.
}

inline bool canonicalHost(std::string_view header,std::uint16_t port) noexcept {
    constexpr std::string_view address="127.0.0.1:";
    if (!header.starts_with(address)) return false;
    std::array<char,5> digits{};
    const auto [end,err]=std::to_chars(digits.data(),digits.data()+digits.size(),port);
    return err==std::errc{} && header.substr(address.size())==
        std::string_view(digits.data(),static_cast<std::size_t>(end-digits.data()));
}

inline unsigned hex(unsigned char c) noexcept {
    if (c>='0' && c<='9') return c-'0';
    if (c>='a' && c<='f') return c-'a'+10U;
    return 0x100U; // An invalid input can never compare equal to a byte.
}

inline bool authenticated(std::string_view authorization,std::span<const std::uint8_t> key) noexcept {
    constexpr std::string_view bearer="Bearer ";
    if (authorization.size()!=bearer.size()+keyBytes*2 || !authorization.starts_with(bearer))
        return false;
    const auto sent=authorization.substr(bearer.size());
    unsigned different=0;
    // No key encoding, allocation or mismatch-dependent return. Branches in
    // hex() only depend on request bytes, never on the provisioned bytes.
    for (std::size_t i=0;i<keyBytes;++i) {
        const auto decoded=(hex(static_cast<unsigned char>(sent[i*2]))<<4U)
                           | hex(static_cast<unsigned char>(sent[i*2+1]));
        different |= decoded ^ key[i];
    }
    return different==0;
}

inline bool headerName(std::string_view actual,std::string_view lower) noexcept {
    if (actual.size()!=lower.size()) return false;
    for (std::size_t i=0;i<actual.size();++i) {
        auto c=actual[i];
        if (c>='A' && c<='Z') c=static_cast<char>(c-'A'+'a');
        if (c!=lower[i]) return false;
    }
    return true;
}

inline Reply error(Status s) {
    switch (s) {
        case Status::denied: return {s,R"({"error":"request_denied"})"};
        case Status::tooLarge: return {s,R"({"error":"request_too_large"})"};
        case Status::malformed: return {s,R"({"error":"invalid_request"})"};
        default: return {};
    }
}

} // namespace detail

// Adapter contract: pass the unmodified bounded accumulated bytes, including
// any already received beyond Content-Length. Await is not an HTTP response;
// close on drop or after any terminal HTTP reply. Never normalize the target,
// strip/merge/rewrite headers, redirect, or process another request per socket.
[[nodiscard]] inline Reply preview(const LocalSession& current,const AcceptedSocket& socket,
                                   std::string_view frame,ReadState state=ReadState::finalBytes) {
    if (current.enable!=Enable::explicitlyEnabledLocally || current.boundPort==0 ||
        !detail::exactLoopback(socket.local) || !detail::exactLoopback(socket.peer) ||
        socket.local.port!=current.boundPort || !detail::sessionHasKey(current.key))
        return {}; // No response from absent/stale authority or non-exact socket endpoints.

    if (frame.size()>maxFrameBytes) return detail::error(Status::tooLarge);
    const auto stop=frame.find("\r\n\r\n");
    if (stop==std::string_view::npos) {
        if (frame.size()>=maxHeaderBytes) return detail::error(Status::tooLarge);
        if (state==ReadState::moreMayArrive) return {Status::awaitBytes,{}};
        return detail::error(Status::malformed);
    }
    if (stop+4>maxHeaderBytes) return detail::error(Status::tooLarge);
    const auto firstBreak=frame.find("\r\n");
    if (firstBreak>=stop || frame.substr(0,firstBreak)!=requestLine)
        return detail::error(Status::malformed);

    auto headers=frame.substr(firstBreak+2,stop-firstBreak-2);
    const auto body=frame.substr(stop+4);
    std::string_view host,authorization;
    std::size_t length=0;
    bool seenHost=false,seenAuth=false,seenType=false,seenLength=false,seenConnection=false;
    while (!headers.empty()) {
        const auto lineBreak=headers.find("\r\n");
        const auto line=headers.substr(0,lineBreak);
        const auto colon=line.find(':');
        if (colon==std::string_view::npos || colon+2>=line.size() || line[colon+1]!=' ')
            return detail::error(Status::malformed);
        const auto key=line.substr(0,colon);
        const auto value=line.substr(colon+2);

        if (detail::headerName(key,"host")) {
            if (seenHost) return detail::error(Status::malformed);
            seenHost=true;
            host=value;
        } else if (detail::headerName(key,"authorization")) {
            if (seenAuth) return detail::error(Status::malformed);
            seenAuth=true;
            authorization=value;
        } else if (detail::headerName(key,"content-type")) {
            if (seenType || value!="application/json") return detail::error(Status::malformed);
            seenType=true;
        } else if (detail::headerName(key,"content-length")) {
            if (seenLength || value.front()=='0' ||
                value.find_first_not_of("0123456789")!=std::string_view::npos)
                return detail::error(Status::malformed);
            seenLength=true;
            for (const auto c:value) {
                length=length*10+static_cast<unsigned>(c-'0');
                if (length>maxBodyBytes) return detail::error(Status::tooLarge);
            }
        } else if (detail::headerName(key,"connection")) {
            if (seenConnection || value!="close") return detail::error(Status::malformed);
            seenConnection=true;
        } else {
            // A no-CORS native client only: reject all Origin (even "null" or
            // exact same origin), Referer, Sec-Fetch-*, cookies, forwarding,
            // Transfer-Encoding/Expect/Upgrade, and all other headers.
            return detail::error(Status::denied);
        }

        if (lineBreak==std::string_view::npos) break;
        headers.remove_prefix(lineBreak+2);
    }
    if (!seenHost || !seenAuth || !detail::canonicalHost(host,current.boundPort) ||
        !detail::authenticated(authorization,current.key))
        return detail::error(Status::denied);
    if (!seenType || !seenLength || body.size()>length)
        return detail::error(Status::malformed); // Also refuses extra/pipelined bytes.
    if (body.size()<length) {
        if (state==ReadState::moreMayArrive) return {Status::awaitBytes,{},length-body.size()};
        return detail::error(Status::malformed);
    }

    // The shared local inspector also supports a Markdown code fence for manual
    // paste. This transport accepts just the bare underlying JSON.
    const auto first=body.find_first_not_of(" \t\r\n");
    if (first==std::string_view::npos || body[first]!='{')
        return detail::error(Status::malformed);

    auto outcome=suggestion_mcp::inspect(body); // Blank neutral-v1 only, no action ticket leaves it.
    if (!outcome.ok)
        return {Status::invalidSuggestion,"{\"error\":\""+outcome.report+"\"}"};
    return {Status::ok,std::move(outcome.report)};
}

} // namespace voxgleam::recommend::loopback
