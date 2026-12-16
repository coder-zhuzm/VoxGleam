#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <stop_token>

namespace voxgleam::rack::mp3probe {
inline constexpr std::uint64_t maxFileBytes=64ULL*1024*1024;
inline constexpr std::uint64_t maxTagPayloadBytes=1024ULL*1024;
inline constexpr unsigned maxSeconds=300;
inline constexpr unsigned pcmFramesPerPacket=1152;

enum class Fault {
    none, cancelled, sizeOutsideLimits, unreadable, unsupportedLeadingTag, noAudio,
    unsupportedFrame, truncatedFrame, streamFormatChanged, detachedReservoir,
    unsupportedVbrTag, damagedInfoTag, durationOutsideLimits, declaredPacketCountMismatch
};
struct Frame {
    unsigned rate{},channels{},bytes{},kbps{},sideBytes{};
};
struct Layout {
    std::uint64_t mpegBegin{}; // first MPEG frame, includes optional Xing/Info
    std::uint64_t audioBegin{}; // first audio frame, excludes leading Xing/Info
    std::uint64_t audioEnd{}; // exclusive, excludes optional ID3v1
    unsigned rate{},channels{},audioPackets{},nominalPcmFrames{};
    std::optional<unsigned> declaredAudioPackets;
    bool hasInfoFrame{},variableBitrate{};
};
struct Result {
    Fault fault{Fault::none};
    std::uint64_t position{};
    std::optional<Layout> layout;
    [[nodiscard]] explicit operator bool() const noexcept { return layout.has_value(); }
};

namespace detail {
constexpr std::uint32_t big(const std::uint8_t* p) noexcept {
    return (std::uint32_t(p[0])<<24)|(std::uint32_t(p[1])<<16)|(std::uint32_t(p[2])<<8)|p[3];
}
inline bool tag(std::span<const std::uint8_t> bytes,const char* text,std::size_t len) noexcept {
    return bytes.size()>=len && std::memcmp(bytes.data(),text,len)==0;
}
} // namespace detail

// The first opt-in decoder fixture is deliberately narrower than generic MP3.
// Accept MPEG-1 Layer III without MPEG CRC/free-format, at 44.1/48 kHz. The
// caller must not interpret a valid header as proof of a valid audio payload.
[[nodiscard]] constexpr std::optional<Frame> frameHeader(std::span<const std::uint8_t,4> bytes) noexcept {
    const auto h=detail::big(bytes.data());
    if ((h&0xffe00000u)!=0xffe00000u || ((h>>19)&3u)!=3u ||
        ((h>>17)&3u)!=1u || !(h&(1u<<16)) || (h&3u)==2u) return {};
    constexpr std::array<unsigned,16> rates{0,32,40,48,56,64,80,96,112,128,160,192,224,256,320,0};
    const auto kbps=rates[(h>>12)&15u];
    const auto index=(h>>10)&3u;
    if (!kbps || index>1) return {};
    const auto rate=index==0?44100u:48000u;
    const auto mono=((h>>6)&3u)==3u;
    const auto bytesPerFrame=(144000u*kbps)/rate+((h>>9)&1u);
    const auto side=mono?17u:32u;
    if (bytesPerFrame<=4+side) return {};
    return Frame{rate,mono?1u:2u,bytesPerFrame,kbps,side};
}

namespace detail {
struct InfoFrame {
    bool found{};
    std::optional<unsigned> audioPackets;
};
inline std::optional<InfoFrame> info(std::span<const std::uint8_t> first,const Frame& packet) noexcept {
    const auto offset=4u+packet.sideBytes; // no CRC in the accepted subset
    const auto field=first.subspan(offset);
    if (!tag(field,"Xing",4) && !tag(field,"Info",4)) return InfoFrame{};
    // Xing/Info's first frame has no external bit reservoir and is skipped
    // as metadata. Accept the common frame-count convention excluding it.
    const auto reservoir=(unsigned(first[4])<<1)|(first[5]>>7);
    if (reservoir || field.size()<8) return {};
    const auto flags=big(field.data()+4);
    if (flags&~15u) return {};
    std::size_t need=8;
    if (flags&1u) need+=4;
    if (flags&2u) need+=4;
    if (flags&4u) need+=100;
    if (flags&8u) need+=4;
    if (field.size()<need) return {};
    InfoFrame result{true,{}};
    if (flags&1u) {
        const auto count=big(field.data()+8);
        if (!count) return {};
        result.audioPackets=static_cast<unsigned>(count);
    }
    return result;
}
} // namespace detail

// ReadAt(offset, out) -> bool must fill out exactly from one already-open,
// bounded local immutable source (false on short/I/O failure). No path, MIME,
// file open, network, codec, or playback here. The owner must prevent path
// substitution and recheck the same handle's physical length and revision
// before using the Layout. Final frame bounds use fileBytes plus headers,
// not an EOF read. Reads include a prefix of the first frame (which can
// contain payload bytes), a reservoir prefix and limited tag markers. Only
// the first MPEG frame is inspected for Xing/Info/VBRI; same-format splices
// can look like continuation. This proves neither decodability nor integrity.
template<class ReadAt>
[[nodiscard]] Result inspect(std::uint64_t fileBytes,ReadAt&& readAt,std::stop_token stop={}) {
    const auto fail=[](Fault fault,std::uint64_t where) {return Result{fault,where,{}};};
    if (stop.stop_requested()) return fail(Fault::cancelled,0);
    if (fileBytes<10 || fileBytes>maxFileBytes) return fail(Fault::sizeOutsideLimits,0);
    const auto read=[&](std::uint64_t at,std::span<std::uint8_t> out) -> Fault {
        if (stop.stop_requested()) return Fault::cancelled;
        if (at>fileBytes || out.size()>fileBytes-at || !readAt(at,out))
            return stop.stop_requested()?Fault::cancelled:Fault::unreadable;
        return stop.stop_requested()?Fault::cancelled:Fault::none;
    };

    Layout result{};
    std::array<std::uint8_t,10> prefix{};
    if (const auto fault=read(0,prefix);fault!=Fault::none) return fail(fault,0);
    if (detail::tag(prefix,"ID3",3)) {
        // Only one leading simple ID3v2.3/v2.4 (no flags/extended header,
        // unsynchronization or footer). Metadata stays opaque to this probe.
        if ((prefix[3]!=3 && prefix[3]!=4) || prefix[4]!=0 || prefix[5]!=0)
            return fail(Fault::unsupportedLeadingTag,0);
        std::uint64_t tagBytes=0;
        for (std::size_t i=6;i<prefix.size();++i) {
            if (prefix[i]>127) return fail(Fault::unsupportedLeadingTag,0);
            tagBytes=(tagBytes<<7)|prefix[i];
        }
        if (tagBytes>maxTagPayloadBytes || tagBytes>fileBytes-prefix.size())
            return fail(Fault::unsupportedLeadingTag,0);
        result.mpegBegin=prefix.size()+tagBytes;
    }

    result.audioBegin=result.mpegBegin;
    auto cursor=result.audioBegin;
    unsigned firstBitrate=0;
    bool firstFrame=true;
    while (cursor<fileBytes) {
        if (stop.stop_requested()) return fail(Fault::cancelled,cursor);
        const auto remaining=fileBytes-cursor;
        if (remaining<4) return fail(Fault::truncatedFrame,cursor);
        std::array<std::uint8_t,4> word{};
        if (const auto fault=read(cursor,word);fault!=Fault::none) return fail(fault,cursor);
        // Only accept the exact 128-byte ID3v1 end position after some audio.
        if (remaining==128 && result.audioPackets>0 && detail::tag(word,"TAG",3)) break;
        const auto frame=frameHeader(word);
        if (!frame) return fail(Fault::unsupportedFrame,cursor);
        if (frame->bytes>remaining) return fail(Fault::truncatedFrame,cursor);
        if (firstFrame) {
            result.rate=frame->rate; result.channels=frame->channels;
            // Enough for both known markers and all supported Xing fields;
            // never read into the next frame while inspecting the header.
            std::array<std::uint8_t,160> shape{};
            auto view=std::span(shape).first(std::min<std::size_t>(shape.size(),frame->bytes));
            if (const auto fault=read(cursor,view);fault!=Fault::none) return fail(fault,cursor);
            if (!std::equal(word.begin(),word.end(),shape.begin())) return fail(Fault::unreadable,cursor);
            if (detail::tag(view.subspan(36),"VBRI",4)) return fail(Fault::unsupportedVbrTag,cursor);
            const auto lead=detail::info(view,*frame);
            if (!lead) return fail(Fault::damagedInfoTag,cursor);
            firstFrame=false;
            if (lead->found) {
                result.hasInfoFrame=true;
                result.declaredAudioPackets=lead->audioPackets;
                if (lead->audioPackets && *lead->audioPackets>maxSeconds*result.rate/pcmFramesPerPacket)
                    return fail(Fault::durationOutsideLimits,cursor);
                cursor+=frame->bytes;
                result.audioBegin=cursor;
                continue;
            }
        } else if (frame->rate!=result.rate || frame->channels!=result.channels) {
            return fail(Fault::streamFormatChanged,cursor);
        }

        if (result.audioPackets==0) {
            // With no preceding audio frame, an initial bit reservoir
            // reference would try to decode bytes we don't have.
            std::array<std::uint8_t,2> reservoir{};
            if (const auto fault=read(cursor+4,reservoir);fault!=Fault::none) return fail(fault,cursor+4);
            if (reservoir[0]!=0 || (reservoir[1]&0x80u)) return fail(Fault::detachedReservoir,cursor);
            firstBitrate=frame->kbps;
        }
        if (result.audioPackets>=maxSeconds*result.rate/pcmFramesPerPacket)
            return fail(Fault::durationOutsideLimits,cursor);
        result.variableBitrate|=frame->kbps!=firstBitrate;
        ++result.audioPackets;
        cursor+=frame->bytes;
    }
    if (stop.stop_requested()) return fail(Fault::cancelled,cursor);
    if (result.audioPackets<2) return fail(Fault::noAudio,cursor);
    if (result.declaredAudioPackets && result.audioPackets!=*result.declaredAudioPackets)
        return fail(Fault::declaredPacketCountMismatch,cursor);
    result.audioEnd=cursor;
    result.nominalPcmFrames=result.audioPackets*pcmFramesPerPacket;
    return {Fault::none,cursor,result};
}

} // namespace voxgleam::rack::mp3probe
