#pragma once

// Offline developer candidate only. Do not wire this into a picker, preview
// job, playback lease or shipped build. Native codec calls are in-process and
// cannot be hard-cancelled. Real untrusted-file integration needs a separately
// reviewed process boundary, an outer timeout, and native coverage.
#include "core/rack/backing_preview.hpp"
#include "core/rack/vg_mp3_frame_probe.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <stop_token>
#include <thread>
#include <vector>

#if defined(VOXGLEAM_ENABLE_APPLE_MP3_WAVEFORM_CANDIDATE) && VOXGLEAM_ENABLE_APPLE_MP3_WAVEFORM_CANDIDATE
#include "apps/desktop/apple_backing_preview.hpp"
#if !defined(__APPLE__) || !defined(TARGET_OS_OSX) || !TARGET_OS_OSX || \
    (!defined(__aarch64__) && !defined(__arm64__)) || !defined(VOXGLEAM_ENABLE_APPLE_AAC_PREVIEW) || \
    !VOXGLEAM_ENABLE_APPLE_AAC_PREVIEW || !defined(SF_DATALESS) || !defined(O_NOFOLLOW_ANY) || \
    !defined(AT_SYMLINK_NOFOLLOW_ANY) || !defined(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES) || \
    !defined(IOPOL_MATERIALIZE_DATALESS_FILES_OFF)
#error "Developer candidate requires Apple Silicon macOS and the existing strict local-file helper"
#endif
#include <AudioToolbox/AudioCodec.h>
#endif

namespace voxgleam::desktop::apple_mp3_candidate {
namespace detail {
namespace mp=rack::mp3probe;
namespace dd=app::detail;
inline constexpr std::size_t maxCompressedBytes=16*1024*1024;
inline constexpr unsigned maxPacketBytes=(144000u*320u)/44100u+1;
inline constexpr unsigned batchPackets=16;
inline constexpr unsigned pcmBlock=4096;
using Bytes=std::span<const std::uint8_t>;

inline void require(bool ok,const char* label) {
    if (!ok) throw dd::Invalid(label);
}

inline bool coherent(Bytes bytes,const mp::Layout& l) noexcept {
    return bytes.size()<=maxCompressedBytes && l.mpegBegin<=l.audioBegin &&
        l.audioBegin<l.audioEnd && l.audioEnd<=bytes.size() &&
        (l.rate==44100 || l.rate==48000) && (l.channels==1 || l.channels==2) &&
        l.audioPackets>=2 && l.audioPackets<=mp::maxSeconds*l.rate/mp::pcmFramesPerPacket &&
        l.nominalPcmFrames==l.audioPackets*mp::pcmFramesPerPacket &&
        l.nominalPcmFrames<=rack::backingLimitFrames;
}

inline mp::Result inspect(Bytes bytes,std::stop_token stop={}) {
    if (stop.stop_requested()) return {mp::Fault::cancelled,0,{}};
    if (bytes.size()>maxCompressedBytes) return {mp::Fault::sizeOutsideLimits,0,{}};
    return mp::inspect(bytes.size(),[bytes](std::uint64_t at,std::span<std::uint8_t> out) {
        if (at>bytes.size() || out.size()>bytes.size()-at) return false;
        std::memcpy(out.data(),bytes.data()+static_cast<std::size_t>(at),out.size());
        return true;
    },stop);
}

struct Packet {
    unsigned offset{},size{};
};
struct Batch {
    std::array<std::uint8_t,batchPackets*maxPacketBytes> data{};
    std::array<Packet,batchPackets> packets{};
    unsigned size{},count{};
};
enum class Pull { packets, eof };

class Cursor {
public:
    Cursor(Bytes bytes,mp::Layout layout) : bytes_(bytes),layout_(layout),at_(layout.audioBegin) {
        require(coherent(bytes_,layout_),"invalid local MP3 packet layout");
    }

    Pull pull(unsigned requested,Batch& batch,std::stop_token stop={}) {
        batch.size=batch.count=0;
        dd::checkpoint(stop);
        if (at_==layout_.audioEnd) {
            require(sent_==layout_.audioPackets,"incomplete MP3 input packet count");
            eof_=true;
            return Pull::eof;
        }
        require(!eof_ && requested>0 && at_<layout_.audioEnd,"invalid MP3 input request");
        const auto max=std::min(requested,batchPackets);
        for (unsigned i=0;i<max && at_<layout_.audioEnd;++i) {
            dd::checkpoint(stop);
            require(sent_<layout_.audioPackets && layout_.audioEnd-at_>=4,"invalid MP3 input boundary");
            const auto f=mp::frameHeader(std::span<const std::uint8_t,4>(bytes_.data()+at_,4));
            require(f && f->rate==layout_.rate && f->channels==layout_.channels &&
                    f->bytes<=maxPacketBytes && f->bytes<=layout_.audioEnd-at_ &&
                    f->bytes<=batch.data.size()-batch.size,"MP3 packet exceeds verified span");
            std::memcpy(batch.data.data()+batch.size,bytes_.data()+at_,f->bytes);
            batch.packets[i]={batch.size,f->bytes};
            batch.size+=f->bytes;
            at_+=f->bytes;
            ++sent_;
            ++batch.count;
        }
        return Pull::packets;
    }

    [[nodiscard]] bool complete() const noexcept {
        return eof_ && at_==layout_.audioEnd && sent_==layout_.audioPackets;
    }

private:
    Bytes bytes_;
    mp::Layout layout_;
    std::uint64_t at_{};
    unsigned sent_{};
    bool eof_{};
};

class Wave {
public:
    Wave(unsigned count,unsigned channels) : count_(count),channels_(channels) {
        require((channels_==1 || channels_==2) && count_>0 && count_<=rack::backingLimitFrames,
                "MP3 waveform dimensions outside limits");
    }

    void append(std::span<const float> samples) {
        const auto frames=samples.size()/channels_;
        require(samples.size()%channels_==0 && frames<=count_-written_,
                "MP3 output larger than packet-derived duration");
        for (std::size_t i=0;i<frames;++i) {
            const auto bin=static_cast<std::size_t>(std::uint64_t(written_)*rack::backingPreviewBins/count_);
            include(left_[bin],samples[i*channels_]);
            include(right_[bin],samples[i*channels_+channels_-1]);
            ++written_;
        }
    }

    // Use exactly the frame-derived nominal length. No partial result, no
    // arbitrary shortage tolerance and no gapless trim. The nominal time
    // includes encoder/decoder priming and end padding, not source duration.
    void finish(rack::BackingPreview& preview,bool inputEof,bool outputEof,std::stop_token stop={}) const {
        dd::checkpoint(stop);
        require(inputEof && outputEof && written_==count_,"incomplete MP3 waveform");
        preview.left=left_;
        preview.right=right_;
    }

private:
    static void include(rack::Envelope& env,float sample) {
        require(std::isfinite(sample),"non-finite MP3 sample");
        const auto x=std::clamp(sample,-1.f,1.f);
        env.low=std::min(env.low,x);
        env.high=std::max(env.high,x);
    }
    std::array<rack::Envelope,rack::backingPreviewBins> left_{},right_{};
    unsigned count_{},channels_{},written_{};
};
} // namespace detail

#if defined(VOXGLEAM_ENABLE_APPLE_MP3_WAVEFORM_CANDIDATE) && VOXGLEAM_ENABLE_APPLE_MP3_WAVEFORM_CANDIDATE
inline constexpr bool compiled=true;
namespace detail {
namespace local=apple_preview_detail;
// Identical fixed software class used by the existing native fixture.
// macOS does not expose the symbolic Apple software manufacturer constant.
inline constexpr AudioClassDescription appleSoftware{
    kAudioDecoderComponentType,kAudioFormatMPEGLayer3,0x6170706cU
};

class Deadline {
public:
    explicit Deadline(std::stop_token stop) : stop_(stop) {}
    void checkpoint() const {
        dd::checkpoint(stop_);
        require(std::chrono::steady_clock::now()<expires_,"local MP3 exceeded cooperative decode budget");
    }
    [[nodiscard]] std::stop_token stop() const noexcept { return stop_; }
private:
    std::stop_token stop_;
    const std::chrono::steady_clock::time_point expires_=std::chrono::steady_clock::now()+std::chrono::seconds(20);
};

class Feed {
public:
    Feed(Bytes bytes,mp::Layout layout,const Deadline& deadline)
        :cursor_(bytes,layout),deadline_(deadline),channels_(layout.channels),
         callLimit_(2*layout.audioPackets+8) {}
    [[nodiscard]] bool healthy() const noexcept { return !faulted_.load(std::memory_order_relaxed); }
    [[nodiscard]] bool complete() const noexcept { return healthy() && cursor_.complete(); }

    static OSStatus supply(AudioConverterRef,UInt32* requested,AudioBufferList* data,
                           AudioStreamPacketDescription** descriptions,void* context) noexcept {
        if (!context || !requested || !data) return kAudioConverterErr_UnspecifiedError;
        auto& self=*static_cast<Feed*>(context);
        const auto need=*requested;
        *requested=0;
        data->mNumberBuffers=1;
        data->mBuffers[0]={0,0,nullptr};
        if (descriptions) *descriptions=nullptr;
        // Consume data only on the synchronous owner thread. This callback
        // touches memory only: no path, FD, stream or device is passed here.
        if (std::this_thread::get_id()!=self.owner_ || !self.healthy()) {
            self.faulted_.store(true,std::memory_order_relaxed);
            return kAudioConverterErr_UnspecifiedError;
        }
        try {
            self.deadline_.checkpoint();
            require(++self.calls_<=self.callLimit_,"excess MP3 input callbacks");
            const auto result=self.cursor_.pull(need,self.batch_,self.deadline_.stop());
            if (result==Pull::eof) {
                data->mBuffers[0].mNumberChannels=self.channels_;
                return noErr;
            }
            require(descriptions && self.batch_.count>0,"expected described MP3 packets");
            for (unsigned i=0;i<self.batch_.count;++i) {
                const auto& p=self.batch_.packets[i];
                self.desc_[i]={static_cast<SInt64>(p.offset),0,p.size};
            }
            *descriptions=self.desc_.data();
            data->mBuffers[0]={self.channels_,self.batch_.size,self.batch_.data.data()};
            *requested=self.batch_.count;
            return noErr;
        } catch (...) {
            self.faulted_.store(true,std::memory_order_relaxed);
            return kAudioConverterErr_UnspecifiedError;
        }
    }

private:
    Cursor cursor_;
    const Deadline& deadline_;
    const UInt32 channels_,callLimit_;
    const std::thread::id owner_=std::this_thread::get_id();
    Batch batch_;
    std::array<AudioStreamPacketDescription,batchPackets> desc_{};
    UInt32 calls_{};
    std::atomic_bool faulted_{false};
};

struct Converter {
    AudioConverterRef ref{};
    Converter()=default;
    Converter(const Converter&)=delete;
    Converter& operator=(const Converter&)=delete;
    ~Converter() { if (ref) (void)::AudioConverterDispose(ref); }
};
inline constexpr AudioFormatFlags pcmFlags=static_cast<AudioFormatFlags>(kAudioFormatFlagsNativeEndian)
    |static_cast<AudioFormatFlags>(kAudioFormatFlagIsPacked)|static_cast<AudioFormatFlags>(kAudioFormatFlagIsFloat);

inline void convert(Bytes bytes,const mp::Layout& l,const Deadline& deadline,rack::BackingPreview& preview) {
    Feed feed(bytes,l,deadline); // Outlives the converter.
    AudioStreamBasicDescription input{};
    input.mSampleRate=l.rate;
    input.mFormatID=kAudioFormatMPEGLayer3;
    input.mFramesPerPacket=mp::pcmFramesPerPacket;
    input.mChannelsPerFrame=l.channels;
    AudioStreamBasicDescription output{};
    output.mSampleRate=l.rate;
    output.mFormatID=kAudioFormatLinearPCM;
    output.mFormatFlags=pcmFlags;
    output.mFramesPerPacket=1;
    output.mChannelsPerFrame=l.channels;
    output.mBitsPerChannel=32;
    output.mBytesPerFrame=output.mBytesPerPacket=l.channels*static_cast<UInt32>(sizeof(float));
    Converter converter;
    deadline.checkpoint();
    const auto opened=::AudioConverterNewSpecific(&input,&output,1,&appleSoftware,&converter.ref);
    deadline.checkpoint();
    require(opened==noErr && converter.ref,"exact Apple MP3 decoder unavailable; no fallback");
    const auto current=[&](AudioConverterPropertyID key) {
        AudioStreamBasicDescription value{};
        UInt32 size=sizeof(value);
        deadline.checkpoint();
        require(::AudioConverterGetProperty(converter.ref,key,&size,&value)==noErr && size==sizeof(value),
                "could not obtain Apple MP3 stream format");
        deadline.checkpoint();
        return value;
    };
    const auto in=current(kAudioConverterCurrentInputStreamDescription);
    const auto out=current(kAudioConverterCurrentOutputStreamDescription);
    require(in.mFormatID==input.mFormatID && in.mSampleRate==input.mSampleRate &&
            in.mChannelsPerFrame==input.mChannelsPerFrame && in.mFramesPerPacket==input.mFramesPerPacket &&
            in.mBytesPerPacket==0,"Apple decoder did not retain the MP3 input format");
    require(out.mFormatID==output.mFormatID && out.mFormatFlags==output.mFormatFlags &&
            out.mSampleRate==output.mSampleRate && out.mChannelsPerFrame==output.mChannelsPerFrame &&
            out.mBitsPerChannel==32 && out.mFramesPerPacket==1 && out.mBytesPerPacket==output.mBytesPerPacket &&
            out.mBytesPerFrame==output.mBytesPerFrame,"Apple decoder did not negotiate exact float PCM");
    Wave wave(l.nominalPcmFrames,l.channels);
    std::array<float,pcmBlock*2> pcm{};
    bool outputEof=false;
    for (unsigned fill=0;fill<2*l.audioPackets+8;++fill) {
        deadline.checkpoint();
        AudioBufferList buffers{};
        buffers.mNumberBuffers=1;
        buffers.mBuffers[0]={l.channels,pcmBlock*output.mBytesPerFrame,pcm.data()};
        UInt32 frames=pcmBlock;
        const auto status=::AudioConverterFillComplexBuffer(converter.ref,&Feed::supply,&feed,&frames,&buffers,nullptr);
        deadline.checkpoint();
        const auto& b=buffers.mBuffers[0];
        require(status==noErr && feed.healthy() && frames<=pcmBlock,"Apple MP3 decode failed");
        if (!frames) { outputEof=true; break; }
        require(buffers.mNumberBuffers==1 && b.mData==pcm.data() && b.mNumberChannels==l.channels &&
                b.mDataByteSize==frames*output.mBytesPerFrame,"Apple MP3 output buffer disagrees with format");
        wave.append(std::span<const float>(pcm).first(frames*l.channels));
    }
    wave.finish(preview,feed.complete(),outputEof,deadline.stop());
}

inline std::vector<std::uint8_t> snapshot(local::LocalFile& source,const Deadline& deadline) {
    require(source.size()<=maxCompressedBytes,"compressed MP3 snapshot exceeds 16 MiB");
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(source.size()));
    constexpr std::size_t block=64*1024;
    for (std::size_t at=0;at<bytes.size();) {
        deadline.checkpoint();
        const auto n=std::min(block,bytes.size()-at);
        require(source.read(at,bytes.data()+at,n)==n,"short MP3 snapshot read");
        at+=n;
    }
    deadline.checkpoint();
    return bytes;
}
} // namespace detail

// Pure opt-in file-to-waveform candidate. Requires a background owner, not
// the UI/thread that services stop or cancel. This does not open audio output,
// decode from an OS media URL, load a plug-in, or write files. Do not treat a
// waveform as proof of compressed integrity or gapless playback duration.
[[nodiscard]] inline rack::BackingPreview read(const std::filesystem::path& path,std::stop_token stop={}) {
    namespace local=apple_preview_detail;
    const detail::Deadline deadline(stop);
    deadline.checkpoint();
    detail::require(local::extension(path)==".mp3","expected a local MP3 file");
    local::ThreadPolicy noDownload(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES,IOPOL_MATERIALIZE_DATALESS_FILES_OFF);
    local::LocalFile source;
    source.stop=stop;
    source.open(path);
    deadline.checkpoint();
    const auto bytes=detail::snapshot(source,deadline);
    source.unchanged(path);
    const auto probed=detail::inspect(bytes,stop);
    deadline.checkpoint();
    detail::require(probed && detail::coherent(bytes,*probed.layout),"MP3 outside the strict frame subset");
    const auto& l=*probed.layout;
    using Clock=std::filesystem::file_time_type::clock;
    const auto mtime=std::chrono::sys_seconds(std::chrono::seconds(source.initial.st_mtimespec.tv_sec))
                    +std::chrono::nanoseconds(source.initial.st_mtimespec.tv_nsec);
    const auto stamp=std::chrono::time_point_cast<Clock::duration>(Clock::from_sys(mtime));
    const app::SourceRevision revision{source.size(),stamp,l.rate,32,kAudioFormatMPEGLayer3,l.channels,0,l.nominalPcmFrames};
    rack::BackingPreview preview{path,{l.rate,32,kAudioFormatMPEGLayer3,l.channels,l.nominalPcmFrames,revision}};
    detail::convert(bytes,l,deadline,preview);
    deadline.checkpoint();
    source.unchanged(path);
    deadline.checkpoint();
    return preview;
}
#else
inline constexpr bool compiled=false;
#endif
} // namespace voxgleam::desktop::apple_mp3_candidate
