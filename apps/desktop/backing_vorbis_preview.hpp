#pragma once
#include "core/rack/backing_preview.hpp"
#include <juce_audio_formats/juce_audio_formats.h>

#if defined(VOXGLEAM_ENABLE_VORBIS_BACKING_PREVIEW) && VOXGLEAM_ENABLE_VORBIS_BACKING_PREVIEW
#if !JUCE_USE_OGGVORBIS || (defined(JUCE_INCLUDE_OGGVORBIS_CODE) && !JUCE_INCLUDE_OGGVORBIS_CODE)
#error "The bounded Vorbis preview needs the repository-pinned, bundled JUCE Vorbis implementation."
#endif

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>

// Declarations for the copy already compiled by pinned JUCE audio_formats.
// No system codec loader or runtime discovery. OggVorbisAudioFormat's public
// reader zero-fills on read errors and reports success; here each packet's
// return value is checked and output length must match the final granule.
namespace juce::OggVorbisNamespace {
#include <juce_audio_formats/codecs/oggvorbis/codec.h>
}

namespace voxgleam::desktop::vorbis_preview_detail {
namespace lib=juce::OggVorbisNamespace;
namespace dd=app::detail;
inline constexpr std::uint32_t formatTag=0x4f676756; // distinct from playable WAV
inline constexpr std::uint64_t headerPacketCap=256ULL*1024;
inline void require(bool ok,const char* text) { if (!ok) throw dd::Invalid(text); }

struct Shape {
    unsigned rate{},channels{};
    std::uint64_t frames{};
    bool operator==(const Shape&) const=default;
};
inline std::uint32_t little(const unsigned char* p) noexcept {
    return p[0]|(std::uint32_t(p[1])<<8)|(std::uint32_t(p[2])<<16)|(std::uint32_t(p[3])<<24);
}
inline bool header(const unsigned char* p,long bytes,unsigned char kind) {
    return bytes>=7 && p && p[0]==kind && std::memcmp(p+1,"vorbis",6)==0;
}
inline Shape identification(const lib::ogg_page& page) {
    const auto* p=page.body;
    require(page.header_len==28 && page.header[27]==30 && page.body_len==30 &&
            header(p,page.body_len,1) && little(p+7)==0,"expected an Ogg Vorbis identification packet");
    const auto shortBlockExp=p[28]&15u,longBlockExp=(p[28]>>4)&15u,rate=little(p+12);
    require((p[11]==1 || p[11]==2) && (rate==44100 || rate==48000) &&
            shortBlockExp>=6 && shortBlockExp<=longBlockExp && longBlockExp<=13 && p[29]==1,
            "expected mono/stereo 44.1 or 48 kHz Vorbis");
    return {rate,p[11],0};
}

class Sync final {
public:
    lib::ogg_sync_state state{};
    Sync() { require(lib::ogg_sync_init(&state)==0,"Vorbis framing unavailable"); }
    ~Sync() { (void)lib::ogg_sync_clear(&state); }
    Sync(const Sync&)=delete;
    Sync& operator=(const Sync&)=delete;
};

// Verify contiguous pages and CRC via ogg_sync_pageseek (negative means skipped
// bytes, including damaged page CRC). No chained/multiplexed streams, longBlockExp
// metadata/packets, permissive repair, trailing data or empty EOS.
template<class Visit>
inline Shape pages(juce::FileInputStream& source,std::uint64_t size,std::stop_token stop,Visit&& visit) {
    require(source.setPosition(0),"could not seek Vorbis source");
    Sync sync;
    Shape shape;
    std::uint64_t read=0,parsed=0,seq=0,packetBytes=0;
    int serial{};
    bool inPacket=false,eos=false;
    for (;;) {
        dd::checkpoint(stop);
        lib::ogg_page page{};
        const auto bytes=lib::ogg_sync_pageseek(&sync.state,&page);
        require(bytes>=0,"damaged Ogg page or checksum");
        if (bytes==0) {
            if (read==size) break;
            const auto wanted=static_cast<int>(std::min<std::uint64_t>(4096,size-read));
            auto* buffer=lib::ogg_sync_buffer(&sync.state,wanted);
            require(buffer && source.read(buffer,wanted)==wanted && lib::ogg_sync_wrote(&sync.state,wanted)==0,
                    "truncated Ogg stream");
            read+=static_cast<unsigned>(wanted);
            continue;
        }
        const auto n=static_cast<std::uint64_t>(bytes);
        require(n<=size-parsed && !eos && seq<100000 && page.header_len>=28 && page.header[4]==0,
                "unsupported Ogg page layout");
        parsed+=n;
        const auto flags=page.header[5];
        const auto laceCount=page.header[26];
        const auto number=lib::ogg_page_pageno(&page);
        require((flags&~7u)==0 && laceCount>0 && page.header_len==27+laceCount &&
                bool(flags&1u)==inPacket && number>=0 && static_cast<std::uint64_t>(number)==seq,
                "discontinuous Ogg page stream");
        if (seq++==0) {
            require(flags==2u && lib::ogg_page_granulepos(&page)==0,"expected a single local Vorbis stream");
            serial=lib::ogg_page_serialno(&page);
            shape=identification(page);
        } else require(!(flags&2u) && lib::ogg_page_serialno(&page)==serial,"chained or multiplexed Ogg is not supported");

        bool closesPacket=false;
        for (unsigned i=0;i<laceCount;++i) {
            const auto len=page.header[27+i];
            packetBytes+=len;
            require(packetBytes<=headerPacketCap,"Vorbis packet exceeds preview limit");
            inPacket=len==255;
            if (!inPacket) { packetBytes=0; closesPacket=true; }
        }
        const auto position=lib::ogg_page_granulepos(&page);
        if (position>=0) {
            const auto frames=static_cast<std::uint64_t>(position);
            require(closesPacket && frames>=shape.frames && frames<=300ULL*shape.rate && frames<=rack::backingLimitFrames,
                    "Vorbis granule outside preview limits");
            shape.frames=frames;
        } else require(position==-1 && !closesPacket,"invalid Vorbis granule");
        eos=bool(flags&4u);
        require(!eos || (!inPacket && position>0 && parsed==size),"truncated or trailing Ogg data");
        visit(page,serial);
    }
    require(eos && parsed==size && shape.frames>0,"Ogg Vorbis stream is incomplete");
    return shape;
}

class Decode final {
public:
    explicit Decode(const Shape& shape,rack::BackingPreview& out) : shape_(shape),out_(out) {
        lib::vorbis_info_init(&info_);
        lib::vorbis_comment_init(&comments_);
    }
    ~Decode() {
        if (block_) (void)lib::vorbis_block_clear(&blockState_);
        if (synthesis_) lib::vorbis_dsp_clear(&pcm_);
        lib::vorbis_comment_clear(&comments_);
        lib::vorbis_info_clear(&info_);
        if (stream_) (void)lib::ogg_stream_clear(&packets_);
    }
    Decode(const Decode&)=delete;
    Decode& operator=(const Decode&)=delete;

    void page(lib::ogg_page& page,int serial,std::stop_token stop) {
        if (!stream_) {
            require(lib::ogg_stream_init(&packets_,serial)==0,"could not initialise Vorbis packet reader");
            stream_=true;
        }
        require(lib::ogg_stream_pagein(&packets_,&page)==0,"Ogg packet framing failed");
        for (;;) {
            dd::checkpoint(stop);
            lib::ogg_packet packet{};
            const auto status=lib::ogg_stream_packetout(&packets_,&packet);
            if (status==0) return;
            require(status==1,"Ogg packet discontinuity");
            if (count_<3) {
                constexpr std::array<unsigned char,3> kinds{1,3,5};
                require(header(packet.packet,packet.bytes,kinds[count_]) &&
                        lib::vorbis_synthesis_headerin(&info_,&comments_,&packet)==0,
                        "invalid Vorbis codec headers");
                if (++count_==3) {
                    require(info_.rate==static_cast<long>(shape_.rate) &&
                            info_.channels==static_cast<int>(shape_.channels),"changed Vorbis metadata");
                    require(lib::vorbis_synthesis_init(&pcm_,&info_)==0,"Vorbis synthesis unavailable");
                    synthesis_=true;
                    require(lib::vorbis_block_init(&pcm_,&blockState_)==0,"Vorbis decoder unavailable");
                    block_=true;
                }
            } else {
                require(lib::vorbis_synthesis(&blockState_,&packet)==0 &&
                        lib::vorbis_synthesis_blockin(&pcm_,&blockState_)==0,
                        "Vorbis audio packet decode failed");
                samples();
            }
        }
    }
    bool complete() const noexcept { return block_ && samples_==shape_.frames; }
private:
    void samples() {
        float** lanes=nullptr;
        const auto count=lib::vorbis_synthesis_pcmout(&pcm_,&lanes);
        require(count>=0 && count<=8192 && static_cast<std::uint64_t>(count)<=shape_.frames-samples_,
                "Vorbis decoded length disagrees with end position");
        if (!count) return;
        require(lanes && lanes[0] && lanes[shape_.channels-1],"Vorbis channel decode failed");
        const auto right=shape_.channels-1;
        for (int i=0;i<count;++i) {
            const auto left=lanes[0][i],r=lanes[right][i];
            require(std::isfinite(left) && std::isfinite(r),"non-finite Vorbis samples");
            const auto bin=static_cast<std::size_t>(samples_++*rack::backingPreviewBins/shape_.frames);
            const auto include=[](rack::Envelope& e,float v) { e.low=std::min(e.low,v); e.high=std::max(e.high,v); };
            include(out_.left[bin],left);
            include(out_.right[bin],r);
        }
        require(lib::vorbis_synthesis_read(&pcm_,count)==0,"Vorbis PCM consumption failed");
    }

    Shape shape_;
    rack::BackingPreview& out_;
    lib::ogg_stream_state packets_{};
    lib::vorbis_info info_{};
    lib::vorbis_comment comments_{};
    lib::vorbis_dsp_state pcm_{};
    lib::vorbis_block blockState_{};
    unsigned count_{};
    std::uint64_t samples_{};
    bool stream_{},synthesis_{},block_{};
};

inline rack::BackingPreview read(const std::filesystem::path& path,const app::SourceRevision& initial,
                                 juce::FileInputStream& source,std::stop_token stop) {
    require(source.getTotalLength()>=0 && static_cast<std::uint64_t>(source.getTotalLength())==initial.fileBytes,
            "Vorbis source changed before preview");
    const auto expected=pages(source,initial.fileBytes,stop,[](lib::ogg_page&,int){});
    auto revision=initial;
    revision.sampleRate=expected.rate; revision.totalFrames=expected.frames; revision.channels=expected.channels;
    revision.bits=32; revision.format=formatTag;
    rack::BackingPreview result{path,{expected.rate,revision.bits,revision.format,expected.channels,expected.frames,revision}};
    Decode decoder(expected,result);
    const auto decoded=pages(source,initial.fileBytes,stop,[&](lib::ogg_page& p,int s){decoder.page(p,s,stop);});
    require(expected==decoded && decoder.complete(),"incomplete Vorbis audio decode");
    return result;
}
} // namespace voxgleam::desktop::vorbis_preview_detail
#endif