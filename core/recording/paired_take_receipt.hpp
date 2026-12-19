// SPDX-License-Identifier: MIT
#pragma once
#include "core/recording/checkpoint_sha256.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string_view>

namespace voxgleam::recording::paired_take_receipt {
using Key=std::array<std::uint8_t,16>;
using Digest=std::array<std::uint8_t,32>;

// Only the publishing owner can allocate persistent keys. Two separately
// published takes have different keys even if their PCM and geometry agree.
// An immutable take key may start at incarnation 1; never recycle the pair
// (take, incarnation) for different bytes, including after restart.
struct Fields {
    Key project{},take{};
    std::uint64_t incarnation{};
    std::uint32_t rate{};
    std::uint64_t firstFrame{},frames{};
    Digest rawPcm{},wetPcm{}; // ordered mono RAW / stereo Wet PCM24; no header/pad
    friend bool operator==(const Fields&,const Fields&)=default;
};

enum class Error { none, size, magic, version, checksum, fields, internal };
struct UntrustedClaim {
    // Merely a checked claim from untrusted metadata. The checksum is not a
    // signature; a valid sidecar provides neither source IO authority nor
    // proof of publication. This module cannot construct a timeline Binding.
    Fields fields;
};
struct Parsed {
    Error error{Error::internal};
    std::optional<UntrustedClaim> claim;
};

inline constexpr std::uint32_t formatVersion=1;
inline constexpr std::size_t payloadBytes=8+4+16+16+8+4+8+8+32+32;
inline constexpr std::size_t encodedBytes=payloadBytes+32;
using Encoded=std::array<std::uint8_t,encodedBytes>;
// Match the paired writer's common RAW/Wet RIFF limit; do not apply the
// unrelated 180-second in-memory review limit to publication receipts.
inline constexpr std::uint64_t maxFrames=(std::numeric_limits<std::uint32_t>::max()-37u)/6u;

namespace detail {
inline constexpr std::array<std::uint8_t,8> magic{'V','G','P','R','E','C','V','1'};
template<class Bytes> [[nodiscard]] constexpr bool nonzero(const Bytes& b) noexcept {
    for(const auto x:b) if(x) return true;
    return false;
}
[[nodiscard]] constexpr int lowerHex(char x) noexcept {
    if(x>='0' && x<='9') return x-'0';
    if(x>='a' && x<='f') return x-'a'+10;
    return -1;
}
[[nodiscard]] inline std::optional<Digest> unhex(std::string_view value) noexcept {
    Digest d{};
    if(value.size()!=2*d.size()) return {};
    for(std::size_t i=0;i<d.size();++i) {
        const auto hi=lowerHex(value[2*i]),lo=lowerHex(value[2*i+1]);
        if(hi<0 || lo<0) return {};
        d[i]=static_cast<std::uint8_t>((hi<<4)|lo);
    }
    return d;
}
[[nodiscard]] inline std::optional<Digest> checksum(std::span<const std::uint8_t> payload) {
    recovery::Sha256 h;
    h.update({reinterpret_cast<const char*>(payload.data()),payload.size()});
    return unhex(h.digest());
}
[[nodiscard]] constexpr bool valid(const Fields& f) noexcept {
    return nonzero(f.project) && nonzero(f.take) && f.incarnation &&
           (f.rate==44100 || f.rate==48000) && f.frames && f.frames<=maxFrames &&
           f.firstFrame<=std::numeric_limits<std::uint64_t>::max()-f.frames &&
           nonzero(f.rawPcm) && nonzero(f.wetPcm);
}
// Version 1 cursor is only used after exact fixed size validation.
struct Sink {
    Encoded& out;
    std::size_t at{};
    template<std::size_t N> void put(const std::array<std::uint8_t,N>& bytes) noexcept {
        for(auto x:bytes) out[at++]=x;
    }
    void number(std::uint64_t x,unsigned n) noexcept {
        for(unsigned j=0;j<n;++j) {out[at++]=static_cast<std::uint8_t>(x); x>>=8;}
    }
};
struct Reader {
    std::span<const std::uint8_t> in;
    std::size_t at{};
    template<std::size_t N> [[nodiscard]] std::array<std::uint8_t,N> take() noexcept {
        std::array<std::uint8_t,N> out{};
        for(auto& x:out) x=in[at++];
        return out;
    }
    [[nodiscard]] std::uint64_t number(unsigned n) noexcept {
        std::uint64_t x{};
        for(unsigned j=0;j<n;++j) x|=std::uint64_t(in[at++])<<(8*j);
        return x;
    }
};
} // namespace detail

// Format adapter only for the already-computed ordered writer digests.
// This does not compute a source hash or attest that the text is from a writer.
[[nodiscard]] inline std::optional<Digest> decodeWriterDigest(std::string_view lowerHex) noexcept {
    auto digest=detail::unhex(lowerHex);
    if(!digest || !detail::nonzero(*digest)) return {};
    return digest;
}

// Fixed size, no path, session token, device, authorizations, or audio bytes.
// LE magic/u32 version/project/take/u64 incarnation/u32 rate/u64 first+frames/
// binary RAW and Wet SHA-256, then 32-byte SHA-256 of those preceding bytes.
[[nodiscard]] inline std::optional<Encoded> encode(const Fields& fields) noexcept try {
    if(!detail::valid(fields)) return {};
    Encoded bytes{};
    detail::Sink s{bytes};
    s.put(detail::magic);s.number(formatVersion,4);s.put(fields.project);s.put(fields.take);
    s.number(fields.incarnation,8);s.number(fields.rate,4);
    s.number(fields.firstFrame,8);s.number(fields.frames,8);
    s.put(fields.rawPcm);s.put(fields.wetPcm);
    const auto sum=detail::checksum(std::span<const std::uint8_t>(bytes).first(payloadBytes));
    if(!sum || s.at!=payloadBytes) return {};
    s.put(*sum);
    return bytes;
} catch(...) {return {};}

[[nodiscard]] inline Parsed parse(std::span<const std::uint8_t> bytes) noexcept try {
    if(bytes.size()!=encodedBytes) return {Error::size,{}};
    detail::Reader r{bytes};
    if(r.take<8>()!=detail::magic) return {Error::magic,{}};
    if(r.number(4)!=formatVersion) return {Error::version,{}};
    const auto sum=detail::checksum(bytes.first(payloadBytes));
    if(!sum) return {Error::internal,{}};
    if(!std::equal(sum->begin(),sum->end(),bytes.begin()+payloadBytes)) return {Error::checksum,{}};
    Fields f{};
    f.project=r.take<16>(); f.take=r.take<16>(); f.incarnation=r.number(8);
    f.rate=static_cast<std::uint32_t>(r.number(4));
    f.firstFrame=r.number(8); f.frames=r.number(8);
    f.rawPcm=r.take<32>(); f.wetPcm=r.take<32>();
    if(r.at!=payloadBytes) return {Error::internal,{}};
    if(!detail::valid(f)) return {Error::fields,{}};
    return {Error::none,UntrustedClaim{f}};
} catch(...) {return {Error::internal,{}};}
} // namespace voxgleam::recording::paired_take_receipt
