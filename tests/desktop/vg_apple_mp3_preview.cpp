// Isolated non-product macOS fixture. Build with the explicit command in its
// handoff only; do not link into the application or load any output device.
#if !defined(__APPLE__) || (!defined(__aarch64__) && !defined(__arm64__))
#error "The Apple MP3 fixture requires native Apple Silicon and the matching macOS SDK."
#endif
#if !defined(VG_APPLE_MP3_OFFLINE_FIXTURE) || !VG_APPLE_MP3_OFFLINE_FIXTURE
#error "Explicit standalone developer fixture opt-in is required."
#endif

// Reuse only the existing secure local-file primitive, not its AAC decoder.
// The private build command enables the header so LocalFile is available.
#include "apps/desktop/apple_backing_preview.hpp"
#include "core/rack/vg_mp3_frame_probe.hpp"
#if !defined(TARGET_OS_OSX) || !TARGET_OS_OSX || !defined(SF_DATALESS) || \
    !defined(O_NOFOLLOW_ANY) || !defined(AT_SYMLINK_NOFOLLOW_ANY) || \
    !defined(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES) || !defined(IOPOL_MATERIALIZE_DATALESS_FILES_OFF)
#error "The existing no-download/no-alias local-file constraints must be available."
#endif

#include <AudioToolbox/AudioCodec.h>
#include <CommonCrypto/CommonDigest.h>

#include <array>
#include <cmath>
#include <iostream>
#include <string_view>
#include <thread>

namespace {
namespace fs=std::filesystem;
namespace mp=voxgleam::rack::mp3probe;
namespace local=voxgleam::desktop::apple_preview_detail;
namespace dd=voxgleam::app::detail;
namespace rack=voxgleam::rack;
using local::require;

constexpr std::uint64_t fileCap=64*1024; // only the tiny offline fixture inputs
constexpr std::uint64_t readCap=fileCap+65536;
constexpr unsigned packetCap=64; // additional to the frame probe's five-minute cap
constexpr unsigned maxPacketBytes=1045;
constexpr unsigned outputBlock=4096;
// Exact class only. Do not list components, choose a best match, use the
// default converter, or fall back to an AudioFile/AVFoundation URL reader.
// Apple's AudioFormat.h names this FourCC 'appl' for its software codec
// manufacturer on iOS; the symbolic name is not exposed on the macOS SDK.
constexpr OSType appleSoftwareManufacturer=0x6170706cU;
constexpr AudioClassDescription appleSoftware{
    kAudioDecoderComponentType,kAudioFormatMPEGLayer3,appleSoftwareManufacturer
};

struct Seal {
    const char* name;
    std::uint64_t bytes;
    std::string_view sha;
};
struct Expected {
    Seal artifact;
    unsigned rate,channels,packets;
    bool vbr;
};
constexpr Expected mono{{"mono-cbr.mp3",8777,
    "02a39307c86efe19df38e417efb4f56acba23d7e43e8bb599730222b0b8d51b4"},44100,1,21,false};
constexpr Expected stereo{{"stereo-vbr.mp3",4585,
    "ab033637e4c31343e4a63babb5c6b1b99798e242e543e7c844382d66bacdd637"},48000,2,22,true};
constexpr Seal wrongMagic{"wrong-magic.mp3",8777,
    "18d2a68dc0a5f7df749629aef3f45f3b663df731737fd95b62bb2f4762f40e25"};
constexpr Seal truncated{"truncated.mp3",8776,
    "ecf22f516904be18cc29ebc35c227950e6cb81fd955099a99f117bdb443b5fa3"};

void checkpoint(const local::LocalFile& file) { dd::checkpoint(file.stop); }
void checkReadBudget(const local::LocalFile& file,std::uint64_t bytes) {
    const auto used=file.bytesRead.load(std::memory_order_relaxed);
    require(used<=readCap && bytes<=readCap-used,"standalone MP3 fixture read limit");
}

bool ownerPrivateDir(const fs::path& dir) {
    struct stat info{};
    return ::fstatat(AT_FDCWD,dir.c_str(),&info,AT_SYMLINK_NOFOLLOW_ANY)==0 &&
        S_ISDIR(info.st_mode) && info.st_uid==::geteuid() && (info.st_mode&0777)==0700 &&
        !(info.st_flags&SF_DATALESS);
}
bool runnerPath(const fs::path& dir) {
    const auto work=dir.parent_path();
    return dir.is_absolute() && dir.lexically_normal()==dir && dir.filename()=="input" &&
        work.parent_path()==fs::path("/private/tmp") && work.filename().native().starts_with("vg-apple-mp3-") &&
        ownerPrivateDir(work) && ownerPrivateDir(dir);
}
void verifySeal(local::LocalFile& file,const fs::path& path,const Seal& stamp) {
    require(file.size()==stamp.bytes && file.size()<=fileCap && file.initial.st_nlink==1,
            "standalone MP3 fixture length or ownership shape differs");
    CC_SHA256_CTX context{};
    require(::CC_SHA256_Init(&context)==1,"could not initialise fixture SHA-256");
    std::array<unsigned char,4096> scratch{};
    for (std::uint64_t at=0;at<stamp.bytes;) {
        checkpoint(file);
        const auto take=static_cast<std::size_t>(std::min<std::uint64_t>(scratch.size(),stamp.bytes-at));
        checkReadBudget(file,take);
        require(file.read(at,scratch.data(),take)==take &&
                ::CC_SHA256_Update(&context,scratch.data(),static_cast<CC_LONG>(take))==1,
                "could not hash fixed fixture bytes");
        at+=take;
    }
    std::array<unsigned char,CC_SHA256_DIGEST_LENGTH> digest{};
    require(::CC_SHA256_Final(digest.data(),&context)==1 && stamp.sha.size()==2*digest.size(),
            "could not finalise fixture SHA-256");
    constexpr std::string_view hex="0123456789abcdef";
    for (std::size_t i=0;i<digest.size();++i)
        require(stamp.sha[2*i]==hex[digest[i]>>4] && stamp.sha[2*i+1]==hex[digest[i]&15u],
                "not the fixed generated fixture SHA-256");
    file.unchanged(path);
}

// File identity and byte length come from the already-open file descriptor.
// Recheck before creating the decoder and after draining it. Do not interpret
// a matched frame header or an unchanged length alone as payload validation.
mp::Layout preflight(local::LocalFile& file,const fs::path& path,const Expected& expected) {
    require(path.extension()==".mp3" && file.size()<=fileCap,"expected a tiny local .mp3 fixture");
    const auto layout=mp::inspect(file.size(),[&](std::uint64_t at,std::span<std::uint8_t> to) {
        checkReadBudget(file,to.size());
        return file.read(at,to.data(),to.size())==to.size();
    },file.stop);
    checkpoint(file);
    require(bool(layout),"MP3 rejected by strict frame probe");
    const auto& l=*layout.layout;
    require(l.rate==expected.rate && l.channels==expected.channels &&
            l.audioPackets==expected.packets && l.audioPackets<=packetCap &&
            l.variableBitrate==expected.vbr && l.hasInfoFrame==expected.vbr &&
            l.audioBegin<l.audioEnd && l.audioEnd<=file.size() &&
            l.nominalPcmFrames==l.audioPackets*mp::pcmFramesPerPacket,
            "not the expected synthetic MP3 shape");
    file.unchanged(path);
    return l;
}

class Feed final {
    static constexpr std::size_t batch=16;
public:
    Feed(local::LocalFile& file,mp::Layout layout)
        :file_(file),layout_(layout),cursor_(layout.audioBegin),owner_(std::this_thread::get_id()) {}
    Feed(const Feed&)=delete;
    Feed& operator=(const Feed&)=delete;
    [[nodiscard]] bool complete() const noexcept {
        return healthy() && eof_ && packetsSent_==layout_.audioPackets && cursor_==layout_.audioEnd;
    }
    [[nodiscard]] bool healthy() const noexcept { return !faulted_.load(std::memory_order_relaxed); }
    [[nodiscard]] unsigned sent() const noexcept { return packetsSent_; }
    [[nodiscard]] unsigned calls() const noexcept { return inputCalls_; }

    static OSStatus supply(AudioConverterRef,UInt32* requested,AudioBufferList* data,
                           AudioStreamPacketDescription** descriptions,void* context) noexcept {
        if (!requested || !data || !context) return kAudioFileUnspecifiedError;
        const auto need=*requested;
        *requested=0;
        if (descriptions) *descriptions=nullptr;
        data->mNumberBuffers=1;
        data->mBuffers[0]={0,0,nullptr};
        auto& self=*static_cast<Feed*>(context);
        if (std::this_thread::get_id()!=self.owner_ || !self.healthy()) {
            self.faulted_.store(true,std::memory_order_relaxed);
            return kAudioConverterErr_UnspecifiedError;
        }
        data->mBuffers[0].mNumberChannels=self.layout_.channels;
        try {
            local::ThreadPolicy noDownload(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES,
                                            IOPOL_MATERIALIZE_DATALESS_FILES_OFF);
            checkpoint(self.file_);
            require(++self.inputCalls_<=2*packetCap,"Apple MP3 input did not drain");
            if (self.cursor_==self.layout_.audioEnd) {
                require(self.packetsSent_==self.layout_.audioPackets,"MP3 input completed at the wrong frame count");
                self.eof_=true;
                return noErr; // documented zero packets ends input and drains pending output
            }
            require(!self.eof_ && need>0 && descriptions,"MP3 decoder did not request described packets");
            const auto wanted=std::min<std::size_t>(need,batch);
            std::size_t wrote=0;
            for (std::size_t i=0;i<wanted && self.cursor_<self.layout_.audioEnd;++i) {
                checkpoint(self.file_);
                require(self.layout_.audioEnd-self.cursor_>=4 &&
                        self.packetsSent_<self.layout_.audioPackets,"invalid MP3 packet boundary");
                const auto frame=self.copyPacket(wrote);
                // The byte count varies; MPEG-1's frame count lives in ASBD,
                // so mVariableFramesInPacket must be zero.
                self.descriptions_[i]={static_cast<SInt64>(wrote),0,frame.bytes};
                wrote+=frame.bytes;
                self.cursor_+=frame.bytes;
                ++self.packetsSent_;
                ++*requested;
            }
            data->mBuffers[0]={self.layout_.channels,static_cast<UInt32>(wrote),self.bytes_.data()};
            *descriptions=self.descriptions_.data();
            return noErr;
        } catch (...) {
            *requested=0;
            // An error must not be converted into successful short EOF or
            // leave a partial packet list visible to the converter.
            data->mBuffers[0]={0,0,nullptr};
            if (descriptions) *descriptions=nullptr;
            self.faulted_.store(true,std::memory_order_relaxed);
            return kAudioConverterErr_UnspecifiedError;
        }
    }
private:
    mp::Frame copyPacket(std::size_t offset) {
        std::array<std::uint8_t,4> prefix{};
        checkReadBudget(file_,prefix.size());
        require(file_.read(cursor_,prefix.data(),prefix.size())==prefix.size(),"short MP3 header");
        const auto f=mp::frameHeader(prefix);
        require(f && f->rate==layout_.rate && f->channels==layout_.channels &&
                f->bytes<=maxPacketBytes && f->bytes<=layout_.audioEnd-cursor_ &&
                offset<=bytes_.size() && f->bytes<=bytes_.size()-offset,
                "MP3 frame changed or crossed the verified span");
        checkReadBudget(file_,f->bytes);
        require(file_.read(cursor_,bytes_.data()+offset,f->bytes)==f->bytes &&
                std::equal(prefix.begin(),prefix.end(),bytes_.begin()+static_cast<std::ptrdiff_t>(offset)),
                "MP3 frame changed while reading");
        return *f;
    }
    local::LocalFile& file_;
    mp::Layout layout_;
    std::array<std::uint8_t,batch*maxPacketBytes> bytes_{};
    std::array<AudioStreamPacketDescription,batch> descriptions_{};
    std::uint64_t cursor_{};
    std::thread::id owner_;
    unsigned packetsSent_{},inputCalls_{};
    std::atomic_bool faulted_{false};
    bool eof_{};
};

struct Converter final {
    AudioConverterRef ref{};
    Converter()=default;
    Converter(const Converter&)=delete;
    Converter& operator=(const Converter&)=delete;
    ~Converter() { if (ref) (void)::AudioConverterDispose(ref); }
};
constexpr AudioFormatFlags linearFlags=static_cast<AudioFormatFlags>(kAudioFormatFlagsNativeEndian)
    |static_cast<AudioFormatFlags>(kAudioFormatFlagIsPacked)
    |static_cast<AudioFormatFlags>(kAudioFormatFlagIsFloat);

AudioStreamBasicDescription inputDescription(const mp::Layout& layout) {
    AudioStreamBasicDescription input{};
    input.mFormatID=kAudioFormatMPEGLayer3;
    input.mSampleRate=layout.rate;
    input.mChannelsPerFrame=layout.channels;
    input.mFramesPerPacket=mp::pcmFramesPerPacket;
    // Variable-size compressed packets are described by Feed::supply.
    return input;
}
AudioStreamBasicDescription outputDescription(const mp::Layout& layout) {
    AudioStreamBasicDescription output{};
    output.mFormatID=kAudioFormatLinearPCM;
    output.mFormatFlags=linearFlags;
    output.mSampleRate=layout.rate;
    output.mChannelsPerFrame=layout.channels;
    output.mFramesPerPacket=1;
    output.mBitsPerChannel=32;
    output.mBytesPerFrame=output.mBytesPerPacket=layout.channels*static_cast<UInt32>(sizeof(float));
    return output;
}
void validateInput(AudioConverterRef ref,const AudioStreamBasicDescription& want) {
    AudioStreamBasicDescription got{};
    UInt32 bytes=sizeof got;
    require(::AudioConverterGetProperty(ref,kAudioConverterCurrentInputStreamDescription,&bytes,&got)==noErr &&
            bytes==sizeof got && got.mFormatID==want.mFormatID && got.mSampleRate==want.mSampleRate &&
            got.mChannelsPerFrame==want.mChannelsPerFrame && got.mFramesPerPacket==want.mFramesPerPacket &&
            got.mBytesPerPacket==0,"Apple MP3 converter changed the input format");
}
void validateOutput(AudioConverterRef ref,const AudioStreamBasicDescription& want) {
    AudioStreamBasicDescription got{};
    UInt32 bytes=sizeof got;
    require(::AudioConverterGetProperty(ref,kAudioConverterCurrentOutputStreamDescription,&bytes,&got)==noErr &&
            bytes==sizeof got && got.mFormatID==want.mFormatID && got.mFormatFlags==want.mFormatFlags &&
            got.mSampleRate==want.mSampleRate && got.mChannelsPerFrame==want.mChannelsPerFrame &&
            got.mFramesPerPacket==1 && got.mBitsPerChannel==32 &&
            got.mBytesPerFrame==want.mBytesPerFrame && got.mBytesPerPacket==want.mBytesPerPacket,
            "Apple MP3 converter did not negotiate exact interleaved float PCM");
}

struct Wave {
    std::array<rack::Envelope,rack::backingPreviewBins> left{},right{};
    std::array<double,2> squares{};
    unsigned frames{},packets{};
};
void record(Wave& wave,const mp::Layout& layout,std::span<const float> frames) {
    const auto channels=layout.channels;
    const auto count=static_cast<unsigned>(frames.size()/channels);
    require(frames.size()%channels==0 && count<=layout.nominalPcmFrames-wave.frames,"Apple MP3 output exceeded packet-derived cap");
    for (unsigned i=0;i<count;++i) {
        const auto l=frames[i*channels],r=frames[i*channels+channels-1];
        require(std::isfinite(l) && std::isfinite(r),"non-finite Apple MP3 output");
        wave.squares[0]+=double(l)*l; wave.squares[1]+=double(r)*r;
        const auto bin=static_cast<std::size_t>(std::uint64_t(wave.frames++)*rack::backingPreviewBins/layout.nominalPcmFrames);
        const auto include=[](rack::Envelope& span,float v) {
            span.low=std::min(span.low,v); span.high=std::max(span.high,v);
        };
        include(wave.left[bin],l); include(wave.right[bin],r);
    }
}

Wave decode(local::LocalFile& file,const fs::path& path,const mp::Layout& layout) {
    Feed feed(file,layout);
    const auto input=inputDescription(layout),output=outputDescription(layout);
    Converter native;
    const auto opened=::AudioConverterNewSpecific(&input,&output,1,&appleSoftware,&native.ref);
    if (opened!=noErr || !native.ref) {
        throw dd::Invalid("exact Apple software MP3 converter unavailable (OSStatus "+
                          std::to_string(opened)+"); no fallback");
    }
    validateInput(native.ref,input);
    validateOutput(native.ref,output);
    std::array<float,outputBlock*2> pcm{};
    Wave wave;
    bool drained=false;
    for (unsigned pass=0;pass<packetCap*2;++pass) {
        checkpoint(file);
        UInt32 wanted=outputBlock;
        AudioBufferList buffers{};
        buffers.mNumberBuffers=1;
        buffers.mBuffers[0]={layout.channels,outputBlock*output.mBytesPerFrame,pcm.data()};
        const auto code=::AudioConverterFillComplexBuffer(native.ref,&Feed::supply,&feed,&wanted,&buffers,nullptr);
        checkpoint(file);
        if (code!=noErr) throw dd::Invalid("Apple software MP3 decode failed (OSStatus "+std::to_string(code)+")");
        require(feed.healthy() && wanted<=outputBlock,"Apple software MP3 decode returned inconsistent data");
        if (!wanted) {
            require(feed.complete(),"Apple MP3 ended PCM before input drained");
            drained=true;
            break;
        }
        const auto& b=buffers.mBuffers[0];
        require(buffers.mNumberBuffers==1 && b.mData==pcm.data() && b.mNumberChannels==layout.channels &&
                b.mDataByteSize==wanted*output.mBytesPerFrame,"Apple MP3 PCM buffer disagrees with negotiated format");
        record(wave,layout,std::span<const float>(pcm).first(wanted*layout.channels));
    }
    // These are short synthetic signals. Loss of more than two nominal MP3
    // frames is not explained by this fixture's accepted padding tolerance.
    require(drained && feed.complete() && feed.calls()<=2*packetCap &&
            wave.frames>0 && wave.frames+2*mp::pcmFramesPerPacket>=layout.nominalPcmFrames,
            "incomplete Apple MP3 decode");
    file.unchanged(path);
    wave.packets=feed.sent();
    return wave;
}

void positive(const fs::path& directory,const Expected& wanted) {
    local::ThreadPolicy noDownload(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES,
                                    IOPOL_MATERIALIZE_DATALESS_FILES_OFF);
    const auto path=directory/wanted.artifact.name;
    local::LocalFile file;
    file.open(path);
    verifySeal(file,path,wanted.artifact);
    const auto layout=preflight(file,path,wanted);
    const auto wave=decode(file,path,layout);
    verifySeal(file,path,wanted.artifact);
    unsigned signalLeft=0,signalRight=0,distinct=0;
    for (std::size_t i=0;i<wave.left.size();++i) {
        const auto& l=wave.left[i]; const auto& r=wave.right[i];
        signalLeft+=l.low<-.005f || l.high>.005f;
        signalRight+=r.low<-.005f || r.high>.005f;
        distinct+=std::abs(l.low-r.low)>.005f || std::abs(l.high-r.high)>.005f;
    }
    const auto leftRms=std::sqrt(wave.squares[0]/wave.frames);
    const auto rightRms=std::sqrt(wave.squares[1]/wave.frames);
    require(signalLeft>350 && signalRight>450 &&
            (wanted.channels==1?distinct==0:(distinct>400 && std::abs(leftRms-rightRms)>.02)),
            "synthetic waveform lacks signal or independent channels");
    std::cout<<"PASS Apple software MP3 offline "<<wanted.rate<<" Hz / "<<wanted.channels
             <<" channels, "<<wave.packets<<" packets, "<<wave.frames<<" decoded frames vs "
             <<layout.nominalPcmFrames<<" nominal; waveform L/R "<<signalLeft<<'/'<<signalRight
             <<", distinct "<<distinct<<'\n';
}

void rejected(const fs::path& directory,const Seal& stamp,mp::Fault why) {
    local::ThreadPolicy noDownload(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES,
                                    IOPOL_MATERIALIZE_DATALESS_FILES_OFF);
    local::LocalFile file;
    const auto path=directory/stamp.name;
    file.open(path);
    verifySeal(file,path,stamp);
    const auto layout=mp::inspect(file.size(),[&](std::uint64_t at,std::span<std::uint8_t> out) {
        checkReadBudget(file,out.size());
        return file.read(at,out.data(),out.size())==out.size();
    });
    require(!layout && layout.fault==why,"negative MP3 fixture did not exercise its expected preflight rejection");
    file.unchanged(path);
    std::cout<<"PASS rejected "<<stamp.name<<" before creating a converter\n";
}
} // namespace

int main(int argc,char** argv) try {
    require(argc==2,"only the private fixture runner can supply the sealed inputs");
    const fs::path dir(argv[1]);
    require(runnerPath(dir),"expected the private generated /private/tmp fixture tree");
    rejected(dir,wrongMagic,mp::Fault::unsupportedFrame);
    rejected(dir,truncated,mp::Fault::truncatedFrame);
    positive(dir,mono);
    positive(dir,stereo);
    return 0;
} catch (const dd::Cancelled&) {
    std::cerr<<"FAIL fixture cancelled\n";
    return 1;
} catch (const std::exception& error) {
    std::cerr<<"FAIL "<<error.what()<<'\n';
    return 1;
}
