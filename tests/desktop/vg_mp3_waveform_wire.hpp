#pragma once
// Developer proof wire format only. Do not expose it as an application service.
#include "core/rack/backing_preview.hpp"
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>

namespace vg::mp3wire {

inline constexpr unsigned bins=640,headerBytes=32;
static_assert(bins==voxgleam::rack::backingPreviewBins);
static_assert(sizeof(float)==4 && std::numeric_limits<float>::is_iec559);
inline constexpr unsigned replyBytes=headerBytes+4*bins*sizeof(float);
inline constexpr unsigned requestBytes=24, maxSnapshotBytes=16u<<20;
inline constexpr std::uint32_t reqMagic=0x3151474du, repMagic=0x3152474du, version=1;
using Request=std::array<std::uint8_t,requestBytes>;
using Reply=std::array<std::uint8_t,replyBytes>;
using Envelope=voxgleam::rack::Envelope;
using Lane=std::array<Envelope,bins>;
static_assert(replyBytes<12*1024);

inline void put(std::span<std::uint8_t> out,unsigned pos,std::uint64_t word,unsigned n) noexcept {
    for (unsigned i=0;i<n;++i) out[pos+i]=static_cast<std::uint8_t>(word>>(8*i));
}
[[nodiscard]] inline std::uint64_t get(std::span<const std::uint8_t> in,unsigned pos,unsigned n) noexcept {
    std::uint64_t word=0;
    for (unsigned i=0;i<n;++i) word|=std::uint64_t(in[pos+i])<<(8*i);
    return word;
}

enum class Mode : std::uint8_t { decode, stallAfterDecode, staleAfterDecode };
struct Started { std::uint64_t ticket{}; unsigned bytes{}; Mode mode{}; };
struct Media {
    unsigned rate{},channels{},frames{};
    friend bool operator==(const Media&,const Media&)=default;
};
struct Wave { Media media; Lane left{},right{}; };

[[nodiscard]] inline Request request(Started packet) noexcept {
    Request raw{};
    put(raw,0,reqMagic,4); put(raw,4,version,4); put(raw,8,packet.ticket,8);
    put(raw,16,packet.bytes,4); put(raw,20,static_cast<unsigned>(packet.mode),4);
    return raw;
}
[[nodiscard]] inline std::optional<Started> readRequest(std::span<const std::uint8_t> raw) noexcept {
    if (raw.size()!=requestBytes || get(raw,0,4)!=reqMagic || get(raw,4,4)!=version ||
        get(raw,8,8)==0 || get(raw,16,4)<12 || get(raw,16,4)>maxSnapshotBytes ||
        get(raw,20,4)>static_cast<unsigned>(Mode::staleAfterDecode)) return {};
    return Started{get(raw,8,8),static_cast<unsigned>(get(raw,16,4)),static_cast<Mode>(get(raw,20,4))};
}
[[nodiscard]] inline bool validMedia(Media m) noexcept {
    return (m.rate==44100 || m.rate==48000) && (m.channels==1 || m.channels==2) &&
        m.frames>=2*1152 && m.frames%1152==0 && m.frames<=300*m.rate;
}
[[nodiscard]] inline Reply encode(std::uint64_t ticket,const Wave& wave) noexcept {
    Reply raw{};
    put(raw,0,repMagic,4); put(raw,4,version,4); put(raw,8,ticket,8);
    put(raw,16,wave.media.rate,4); put(raw,20,wave.media.channels,4);
    put(raw,24,wave.media.frames,4); put(raw,28,bins,4);
    unsigned off=headerBytes;
    for (const auto* lane:{&wave.left,&wave.right}) {
        for (const auto& e:*lane) {
            put(raw,off,std::bit_cast<std::uint32_t>(e.low),4);
            put(raw,off+4,std::bit_cast<std::uint32_t>(e.high),4);
            off+=8;
        }
    }
    return raw;
}
[[nodiscard]] inline std::optional<Wave> decode(std::span<const std::uint8_t> raw,
        std::uint64_t expectedTicket,Media expected) noexcept {
    if (raw.size()!=replyBytes || !expectedTicket || get(raw,0,4)!=repMagic || get(raw,4,4)!=version ||
        get(raw,8,8)!=expectedTicket || get(raw,28,4)!=bins || !validMedia(expected)) return {};
    const Media got{static_cast<unsigned>(get(raw,16,4)),static_cast<unsigned>(get(raw,20,4)),
                    static_cast<unsigned>(get(raw,24,4))};
    if (got!=expected) return {};
    Wave result{got};
    unsigned off=headerBytes;
    for (auto* lane:{&result.left,&result.right}) {
        for (auto& e:*lane) {
            const auto f=[&](unsigned at) {return std::bit_cast<float>(static_cast<std::uint32_t>(get(raw,at,4)));};
            // Bins start at zero; their extrema must bracket it.
            e={f(off),f(off+4)}; off+=8;
            if (!std::isfinite(e.low) || !std::isfinite(e.high) ||
                e.low < -1.f || e.low > 0.f || e.high < 0.f || e.high > 1.f) return {};
        }
    }
    if (got.channels==1) {
        for (unsigned i=0;i<bins;++i)
            if (result.left[i].low!=result.right[i].low || result.left[i].high!=result.right[i].high) return {};
    }
    return result;
}

} // namespace vg::mp3wire
