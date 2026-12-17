#pragma once
// Decode-only application IPC contract. Transport still owns EOF, deadline,
// process identity and reaping; parsing a packet grants none of those.
#include "core/rack/backing_preview.hpp"
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>

namespace voxgleam::rack::mp3_worker {
inline constexpr std::uint32_t requestTag=0x3251504du, replyTag=0x3252504du, version=1;
inline constexpr unsigned minBytes=12, maxBytes=16u*1024*1024;
inline constexpr unsigned reqSize=24, headerSize=32, replySize=headerSize+16*backingPreviewBins;
static_assert(replySize<12*1024 && sizeof(float)==4 && std::numeric_limits<float>::is_iec559);
using Request=std::array<std::uint8_t,reqSize>;
using Reply=std::array<std::uint8_t,replySize>;
using Lane=std::array<Envelope,backingPreviewBins>;
struct Job { std::uint64_t id{}; std::uint32_t bytes{}; };
struct Media {
    std::uint32_t rate{},channels{},frames{};
    friend bool operator==(const Media&,const Media&)=default;
};
struct Wave { Media media; Lane left{},right{}; };

namespace detail {
inline void put(std::span<std::uint8_t> out,unsigned offset,std::uint64_t value,unsigned count) noexcept {
    for(unsigned i=0;i<count;++i) out[offset+i]=static_cast<std::uint8_t>(value>>(8*i));
}
inline std::uint64_t get(std::span<const std::uint8_t> in,unsigned offset,unsigned count) noexcept {
    std::uint64_t value{};
    for(unsigned i=0;i<count;++i) value|=std::uint64_t(in[offset+i])<<(8*i);
    return value;
}
inline bool valid(Job j) noexcept { return j.id && j.bytes>=minBytes && j.bytes<=maxBytes; }
inline bool valid(Media m) noexcept {
    return (m.rate==44100 || m.rate==48000) && (m.channels==1 || m.channels==2) &&
           m.frames>=2304 && m.frames%1152==0 && m.frames<=300*m.rate &&
           m.frames<=backingLimitFrames;
}
inline bool valid(const Envelope& e) noexcept {
    return std::isfinite(e.low) && std::isfinite(e.high) &&
           e.low>=-1.f && e.low<=0.f && e.high>=0.f && e.high<=1.f;
}
inline bool valid(const Wave& w) noexcept {
    if(!valid(w.media)) return false;
    for(unsigned i=0;i<backingPreviewBins;++i) {
        const auto& a=w.left[i]; const auto& b=w.right[i];
        if(!valid(a) || !valid(b) || (w.media.channels==1 && (a.low!=b.low || a.high!=b.high)))
            return false;
    }
    return true;
}
}
inline std::optional<Request> encodeRequest(Job job) noexcept {
    if(!detail::valid(job)) return {};
    Request out{};
    detail::put(out,0,requestTag,4); detail::put(out,4,version,4);
    detail::put(out,8,job.id,8); detail::put(out,16,job.bytes,4);
    return out; // reserved flags at byte 20; no debug modes, paths or names
}
inline std::optional<Job> decodeRequest(std::span<const std::uint8_t> in) noexcept {
    if(in.size()!=reqSize || detail::get(in,0,4)!=requestTag ||
       detail::get(in,4,4)!=version || detail::get(in,20,4)!=0) return {};
    const Job result{detail::get(in,8,8),static_cast<std::uint32_t>(detail::get(in,16,4))};
    if(!detail::valid(result)) return {};
    return result;
}
inline std::optional<Reply> encodeReply(std::uint64_t job,const Wave& wave) noexcept {
    if(!job || !detail::valid(wave)) return {};
    Reply out{};
    detail::put(out,0,replyTag,4); detail::put(out,4,version,4); detail::put(out,8,job,8);
    detail::put(out,16,wave.media.rate,4); detail::put(out,20,wave.media.channels,4);
    detail::put(out,24,wave.media.frames,4); detail::put(out,28,backingPreviewBins,4);
    unsigned offset=headerSize;
    for(const auto* lane:{&wave.left,&wave.right}) for(const auto& e:*lane) {
        detail::put(out,offset,std::bit_cast<std::uint32_t>(e.low),4);
        detail::put(out,offset+4,std::bit_cast<std::uint32_t>(e.high),4);
        offset+=8;
    }
    return out;
}
// 'expected' is from the parent's strict probe of the same retained snapshot,
// never metadata claimed by the child; caller must separately confirm source.
inline std::optional<Wave> decodeReply(std::span<const std::uint8_t> in,
        std::uint64_t activeJob,Media expected) noexcept {
    if(in.size()!=replySize || !activeJob || !detail::valid(expected) ||
       detail::get(in,0,4)!=replyTag || detail::get(in,4,4)!=version ||
       detail::get(in,8,8)!=activeJob || detail::get(in,16,4)!=expected.rate ||
       detail::get(in,20,4)!=expected.channels || detail::get(in,24,4)!=expected.frames ||
       detail::get(in,28,4)!=backingPreviewBins) return {};
    Wave out{expected};
    unsigned offset=headerSize;
    for(auto* lane:{&out.left,&out.right}) for(auto& e:*lane) {
        e.low=std::bit_cast<float>(static_cast<std::uint32_t>(detail::get(in,offset,4)));
        e.high=std::bit_cast<float>(static_cast<std::uint32_t>(detail::get(in,offset+4,4)));
        offset+=8;
    }
    if(!detail::valid(out)) return {};
    return out;
}
} // namespace voxgleam::rack::mp3_worker
