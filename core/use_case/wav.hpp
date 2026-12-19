#pragma once
#include "types.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <fstream>
#include <limits>
#include <string_view>
#include <vector>

namespace voxgleam::app::detail {
namespace fs=std::filesystem;
struct Wav { unsigned rate,bits,format; std::vector<float> samples; };
inline std::uint32_t u32(const unsigned char* b) {
    return std::uint32_t(b[0]) | std::uint32_t(b[1])<<8 |
           std::uint32_t(b[2])<<16 | std::uint32_t(b[3])<<24;
}
inline std::uint16_t u16(const unsigned char* b) {
    return static_cast<std::uint16_t>(b[0] | unsigned(b[1])<<8);
}
inline bool tag(const unsigned char* b, std::string_view match) {
    return std::equal(match.begin(),match.end(),b);
}
inline SourceRevision metadata(const fs::path& path) {
    std::error_code e;
    if(!fs::is_regular_file(path,e)||e) throw Invalid("not a regular input file");
    auto size=fs::file_size(path,e);
    if(e) throw Invalid("WAV size unavailable");
    auto time=fs::last_write_time(path,e);
    if(e) throw Invalid("WAV revision unavailable");
    return {size,time};
}

// Generic RIFF header/sample validation only. readAt is the caller's exact
// bounded data source; it must either fill the requested bytes or fail. This
// seam does not open a path or confer native selection/identity evidence.
template<class ReadAt>
[[nodiscard]] SourceInfo inspectWavReader(SourceRevision r,std::stop_token stop,ReadAt&& readAt) {
    checkpoint(stop);
    if(r.fileBytes<44||r.fileBytes>std::uint64_t(std::numeric_limits<std::uint32_t>::max())+8)
        throw Invalid("WAV size out of RIFF range (RF64 not supported)");
    std::array<unsigned char,16> b{};
    readAt(0,b.data(),12);
    if(!tag(b.data(),"RIFF")||!tag(b.data()+8,"WAVE")||
       std::uint64_t(u32(b.data()+4))+8!=r.fileBytes)
        throw Invalid("invalid RIFF/WAVE");
    bool fmt=false;
    std::uint64_t dataBytes=0;
    unsigned align=0, byteRate=0;
    std::size_t chunks=0;
    for(std::uint64_t offset=12;offset<r.fileBytes;) {
        checkpoint(stop);
        if(++chunks>65536) throw Invalid("too many WAV chunks");
        if(r.fileBytes-offset<8) throw Invalid("truncated chunk header");
        readAt(offset,b.data(),8);
        std::uint64_t n=u32(b.data()+4);
        if(n+(n&1)>r.fileBytes-offset-8) throw Invalid("truncated chunk");
        if(tag(b.data(),"fmt ")) {
            if(fmt||n<16) throw Invalid("invalid fmt chunk");
            fmt=true; readAt(offset+8,b.data(),16);
            r.format=u16(b.data()); r.sampleRate=u32(b.data()+4); r.bits=u16(b.data()+14);
            r.channels=u16(b.data()+2);
            if((r.channels!=1&&r.channels!=2)||(r.sampleRate!=44100&&r.sampleRate!=48000))
                throw Invalid("expected mono/stereo 44.1/48 kHz WAV");
            byteRate=u32(b.data()+8); align=u16(b.data()+12);
        } else if(tag(b.data(),"data")) {
            if(r.audioOffset) throw Invalid("duplicate data");
            r.audioOffset=offset+8; dataBytes=n;
        }
        offset+=8+n+(n&1);
    }
    const unsigned stride=(r.bits/8)*r.channels;
    if(!fmt||!r.audioOffset||!dataBytes) throw Invalid("missing fmt or audio data");
    if(!((r.format==1&&(r.bits==16||r.bits==24))||(r.format==3&&r.bits==32))||
       align!=stride||byteRate!=r.sampleRate*stride||dataBytes%stride)
        throw Invalid("expected canonical PCM16/24 or IEEE float32 WAV");
    r.totalFrames=dataBytes/stride;
    return {r.sampleRate,r.bits,r.format,r.channels,r.totalFrames,r};
}

[[nodiscard]] inline SampleRange selectedWavRange(const SourceInfo& info,std::optional<SampleRange> wanted) {
    auto r=wanted.value_or(SampleRange{0,info.totalFrames});
    if(!r.frameCount||r.startFrame>=info.totalFrames||r.frameCount>info.totalFrames-r.startFrame)
        throw Invalid("selection outside source WAV");
    if(r.frameCount>std::uint64_t(info.sampleRate)*maxSelectionSeconds)
        throw Invalid("select a mono excerpt of no more than "+std::to_string(maxSelectionSeconds)+" seconds");
    return r;
}

// Use only a verified header and the SAME caller-owned byte source.
template<class ReadAt>
[[nodiscard]] Wav decodeWavReader(const SourceInfo& info,SampleRange requested,std::stop_token stop,
                                  std::optional<unsigned> channel,ReadAt&& readAt) {
    const auto r=selectedWavRange(info,requested);
    checkpoint(stop);
    if((!channel&&info.channels!=1)||(channel&&*channel>=info.channels))
        throw Invalid("select a valid WAV channel explicitly: 0=left/mono, 1=right");
    const auto sampleBytes=info.bits/8, stride=sampleBytes*info.channels;
    const auto channelOffset=channel.value_or(0)*sampleBytes;
    Wav w{info.sampleRate,info.bits,info.format,{}};
    w.samples.reserve(static_cast<std::size_t>(r.frameCount));
    constexpr std::size_t framesPerRead=8192;
    std::array<unsigned char,framesPerRead*8> data{};
    for(std::uint64_t i=0;i<r.frameCount;) {
        checkpoint(stop);
        const auto n=static_cast<std::size_t>(std::min<std::uint64_t>(framesPerRead,r.frameCount-i));
        readAt(info.revision.audioOffset+(r.startFrame+i)*stride,data.data(),n*stride);
        for(std::size_t j=0;j<n*stride;j+=stride) {
            const auto* b=data.data()+j+channelOffset;
            float value{};
            if(w.format==3) value=std::bit_cast<float>(u32(b));
            else {
                const std::uint32_t raw=w.bits==16?u16(b):u16(b)|(std::uint32_t(b[2])<<16);
                const auto sign=std::uint32_t(1)<<(w.bits-1);
                const auto signedRaw=(raw&sign)?static_cast<std::int32_t>(raw)-static_cast<std::int32_t>(2*sign)
                                              :static_cast<std::int32_t>(raw);
                value=static_cast<float>(signedRaw)/sign;
            }
            if(!std::isfinite(value)) throw Invalid("non-finite sample in selected audio");
            w.samples.push_back(value);
        }
        i+=n;
    }
    return w;
}

struct WavSource {
    fs::path path;
    SourceInfo info{};
    std::ifstream input;
    void readAt(std::uint64_t offset,unsigned char* dst,std::size_t size) {
        input.seekg(static_cast<std::streamoff>(offset));
        if(!input.read(reinterpret_cast<char*>(dst),static_cast<std::streamsize>(size)))
            throw Invalid("unreadable or changed WAV source");
    }
    explicit WavSource(const fs::path& file,std::stop_token stop={}) : path(file) {
        checkpoint(stop);
        auto r=metadata(path);
        if(r.fileBytes<44||r.fileBytes>std::uint64_t(std::numeric_limits<std::uint32_t>::max())+8)
            throw Invalid("WAV size out of RIFF range (RF64 not supported)");
        input.open(path,std::ios::binary);
        info=inspectWavReader(r,stop,[&](auto offset,auto* bytes,auto size){readAt(offset,bytes,size);});
        checkRevision();
    }
    void checkRevision() const {
        const auto r=metadata(path);
        if(r.fileBytes!=info.revision.fileBytes||r.lastWrite!=info.revision.lastWrite)
            throw Invalid("source revision changed; reopen the WAV and select the excerpt again");
    }
    [[nodiscard]] SampleRange selected(std::optional<SampleRange> wanted) const {
        return selectedWavRange(info,wanted);
    }
    [[nodiscard]] Wav decode(SampleRange r,std::stop_token stop={},std::optional<unsigned> channel={}) {
        r=selected(r);
        checkpoint(stop); checkRevision();
        auto w=decodeWavReader(info,r,stop,channel,[&](auto offset,auto* bytes,auto size) {
            input.seekg(static_cast<std::streamoff>(offset));
            if(!input.read(reinterpret_cast<char*>(bytes),static_cast<std::streamsize>(size)))
                throw Invalid("selection truncated while reading");
        });
        checkRevision(); return w;
    }
};
inline Wav read_wav(const fs::path& p) {
    WavSource reader(p);
    return reader.decode(reader.selected(std::nullopt));
}
inline void integer(std::ostream& f,std::uint32_t n,int bytes) {
    for(int i=0;i<bytes;++i) f.put(static_cast<char>((n>>(8*i))&255));
}
inline void write_wav(const fs::path& p,unsigned rate,const std::vector<float>& x,std::stop_token stop={}) {
    std::ofstream f(p,std::ios::binary); f.exceptions(std::ios::failbit|std::ios::badbit);
    const auto n=static_cast<std::uint32_t>(x.size()*4);
    f.write("RIFF",4); integer(f,48+n,4); f.write("WAVEfmt ",8); integer(f,16,4);
    integer(f,3,2); integer(f,1,2); integer(f,rate,4); integer(f,rate*4,4); integer(f,4,2); integer(f,32,2);
    f.write("fact",4); integer(f,4,4); integer(f,static_cast<std::uint32_t>(x.size()),4);
    f.write("data",4); integer(f,n,4);
    for(std::size_t i=0;i<x.size();++i) {
        if((i&8191)==0) checkpoint(stop);
        integer(f,std::bit_cast<std::uint32_t>(x[i]),4);
    }
    f.close();
}
} // namespace voxgleam::app::detail
