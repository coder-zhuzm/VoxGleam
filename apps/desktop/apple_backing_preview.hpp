#pragma once
#include "core/rack/backing_preview.hpp"

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

#if defined(VOXGLEAM_ENABLE_APPLE_AAC_PREVIEW) && VOXGLEAM_ENABLE_APPLE_AAC_PREVIEW \
    && defined(TARGET_OS_OSX) && TARGET_OS_OSX && (defined(__aarch64__) || defined(__arm64__))
#include <AudioToolbox/AudioToolbox.h>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <fcntl.h>
#include <sys/mount.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#endif

namespace voxgleam::desktop {
namespace apple_preview_detail {
namespace dd=app::detail;

inline std::string extension(const std::filesystem::path& path) {
    auto name=path.extension().string();
    for (auto& ch:name) if (ch>='A' && ch<='Z') ch=static_cast<char>(ch+'a'-'A');
    return name;
}

#if defined(VOXGLEAM_ENABLE_APPLE_AAC_PREVIEW) && VOXGLEAM_ENABLE_APPLE_AAC_PREVIEW \
    && defined(TARGET_OS_OSX) && TARGET_OS_OSX && (defined(__aarch64__) || defined(__arm64__)) \
    && defined(SF_DATALESS) && defined(O_NOFOLLOW_ANY) && defined(AT_SYMLINK_NOFOLLOW_ANY) \
    && defined(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES)

inline constexpr bool available=true;
inline void require(bool ok,const char* label) { if (!ok) throw dd::Invalid(label); }

struct ThreadPolicy {
    int type{}, previous{};
    explicit ThreadPolicy(int kind,int value) : type(kind),previous(::getiopolicy_np(kind,IOPOL_SCOPE_THREAD)) {
        require(previous>=0 && ::setiopolicy_np(kind,IOPOL_SCOPE_THREAD,value)==0,
                "local-only file policy unavailable");
    }
    ThreadPolicy(const ThreadPolicy&)=delete;
    ThreadPolicy& operator=(const ThreadPolicy&)=delete;
    ~ThreadPolicy() { (void)::setiopolicy_np(type,IOPOL_SCOPE_THREAD,previous); }
};

inline bool sameFile(const struct stat& a,const struct stat& b) noexcept {
    return a.st_dev==b.st_dev && a.st_ino==b.st_ino && a.st_size==b.st_size
        && a.st_mode==b.st_mode && a.st_flags==b.st_flags
        && a.st_mtimespec.tv_sec==b.st_mtimespec.tv_sec && a.st_mtimespec.tv_nsec==b.st_mtimespec.tv_nsec
        && a.st_ctimespec.tv_sec==b.st_ctimespec.tv_sec && a.st_ctimespec.tv_nsec==b.st_ctimespec.tv_nsec;
}

inline bool underMount(std::string_view path,std::string_view prefix) {
    const auto fold=[](char c) { return c>='A' && c<='Z' ? static_cast<char>(c+'a'-'A') : c; };
    return path.size()>=prefix.size() && std::equal(prefix.begin(),prefix.end(),path.begin(),
             [&](char a,char b){return fold(a)==fold(b);})
        && (path.size()==prefix.size() || prefix=="/" || path[prefix.size()]=='/');
}
inline void excludeRemoteMounts(std::string_view path) {
    require(!underMount(path,"/net") && !underMount(path,"/Network") && !underMount(path,"/home"),
            "automount paths are not eligible for AAC preview");
    // Read the cached VFS mount table, not the network filesystem itself.
    const int count=::getfsstat(nullptr,0,MNT_NOWAIT);
    require(count>0 && count<=4096,"could not verify local AAC mount");
    std::vector<struct statfs> mounts(static_cast<std::size_t>(count)+16);
    const int listed=::getfsstat(mounts.data(),static_cast<int>(mounts.size()*sizeof(struct statfs)),MNT_NOWAIT);
    require(listed>0 && static_cast<std::size_t>(listed)<mounts.size(),"AAC mount listing changed");
    for (int i=0;i<listed;++i) {
        const auto& mount=mounts[static_cast<std::size_t>(i)];
        require((mount.f_flags&MNT_LOCAL) || !underMount(path,mount.f_mntonname),
                "network mounts are not eligible for AAC preview");
    }
}

struct LocalFile {
    int fd=-1;
    struct stat initial{};
    std::stop_token stop;
    std::atomic<std::uint64_t> bytesRead{0};
    LocalFile()=default;
    LocalFile(const LocalFile&)=delete;
    LocalFile& operator=(const LocalFile&)=delete;
    ~LocalFile() { if (fd>=0) (void)::close(fd); }

    void open(const std::filesystem::path& path) {
        constexpr std::uint64_t maxBytes=64ULL*1024*1024;
        require(path.is_absolute() && path.lexically_normal()==path && !path.native().starts_with("//")
                && path.native().find('\0')==std::string::npos, "choose a regular local AAC file");
        excludeRemoteMounts(path.native());
        struct stat observed{};
        require(::fstatat(AT_FDCWD,path.c_str(),&observed,AT_SYMLINK_NOFOLLOW_ANY)==0
                && S_ISREG(observed.st_mode) && !(observed.st_flags&SF_DATALESS)
                && observed.st_size>=12 && static_cast<std::uint64_t>(observed.st_size)<=maxBytes,
                "AAC path is unavailable or outside local preview limits");
        // Metadata-only mount check before opening the file content.
        struct statfs mount{};
        require(::statfs(path.c_str(),&mount)==0 && (mount.f_flags&MNT_LOCAL),
                "AAC preview requires a local volume");
        fd=::open(path.c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW_ANY|O_NONBLOCK|O_NOCTTY);
        require(fd>=0 && ::fstatfs(fd,&mount)==0 && (mount.f_flags&MNT_LOCAL)
                && ::fstat(fd,&initial)==0 && sameFile(initial,observed),"AAC file changed or is unavailable");
    }
    void unchanged(const std::filesystem::path& path) const {
        excludeRemoteMounts(path.native());
        struct stat fdNow{}, pathNow{};
        require(::fstat(fd,&fdNow)==0 && sameFile(initial,fdNow)
                && ::fstatat(AT_FDCWD,path.c_str(),&pathNow,AT_SYMLINK_NOFOLLOW_ANY)==0
                && sameFile(initial,pathNow), "AAC file changed during preview");
    }
    [[nodiscard]] std::uint64_t size() const { return static_cast<std::uint64_t>(initial.st_size); }
    std::size_t read(std::uint64_t start,void* destination,std::size_t count) {
        constexpr std::uint64_t budget=512ULL*1024*1024;
        dd::checkpoint(stop);
        require(start<=size() && count<=size()-start,"AAC input span");
        auto before=bytesRead.load(std::memory_order_relaxed);
        do { require(before<=budget && count<=budget-before,"AAC input byte budget"); }
        while (!bytesRead.compare_exchange_weak(before,before+count,std::memory_order_relaxed));
        auto* bytes=static_cast<unsigned char*>(destination);
        std::size_t done=0;
        while(done<count) {
            dd::checkpoint(stop);
            const auto result=::pread(fd,bytes+done,count-done,static_cast<off_t>(start+done));
            if (result<0 && errno==EINTR) continue;
            require(result>0,"AAC file became unreadable");
            done+=static_cast<std::size_t>(result);
        }
        return done;
    }
    static SInt64 length(void* client) noexcept { return static_cast<SInt64>(static_cast<LocalFile*>(client)->size()); }
    static OSStatus get(void* client,SInt64 start,UInt32 count,void* destination,UInt32* actual) noexcept {
        *actual=0;
        try {
            // Also guard the callback thread; no policy change at process scope.
            ThreadPolicy noDownload(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES,IOPOL_MATERIALIZE_DATALESS_FILES_OFF);
            auto& self=*static_cast<LocalFile*>(client);
            if (start<0 || static_cast<std::uint64_t>(start)>self.size()) return kAudioFilePositionError;
            const auto n=std::min<std::uint64_t>(count,self.size()-static_cast<std::uint64_t>(start));
            *actual=static_cast<UInt32>(self.read(static_cast<std::uint64_t>(start),destination,static_cast<std::size_t>(n)));
            return noErr;
        } catch (...) { return kAudioFileUnspecifiedError; }
    }
};

inline std::uint32_t big(const unsigned char* bytes) {
    return (std::uint32_t(bytes[0])<<24)|(std::uint32_t(bytes[1])<<16)|(std::uint32_t(bytes[2])<<8)|bytes[3];
}
struct Box { std::string_view type; std::uint64_t data{}, end{}; };
template<class Visit>
inline void boxes(LocalFile& source,std::uint64_t start,std::uint64_t end,Visit&& visit) {
    for (unsigned count=0;start<end;++count) {
        require(count<4096 && end-start>=8,"invalid M4A box layout");
        std::array<unsigned char,16> b{};
        source.read(start,b.data(),8);
        std::uint64_t length=big(b.data()), header=8;
        const std::string_view type(reinterpret_cast<const char*>(b.data()+4),4);
        if (length==1) {
            require(end-start>=16,"invalid extended M4A box");
            source.read(start+8,b.data()+8,8);
            length=(std::uint64_t(big(b.data()+8))<<32)|big(b.data()+12); header=16;
        }
        require(length>=header && length<=end-start,"invalid M4A box size");
        visit(Box{type,start+header,start+length});
        start+=length;
    }
}
inline std::pair<std::uint64_t,std::uint64_t> only(LocalFile& f,std::uint64_t start,std::uint64_t end,
                                                 std::string_view name) {
    std::pair<std::uint64_t,std::uint64_t> result{};
    boxes(f,start,end,[&](const Box& b) {
        if (b.type=="rmra" || b.type=="rmda") throw dd::Invalid("reference movie not allowed");
        if (b.type==name) {
            require(result.second==0,"multiple M4A tracks or sections not supported");
            result={b.data,b.end};
        }
    });
    require(result.second!=0,"missing self-contained M4A section");
    return result;
}
inline void verifyM4a(LocalFile& f) {
    bool first=true, media=false;
    boxes(f,0,f.size(),[&](const Box& b) {
        if (first) require(b.type=="ftyp" && b.end-b.data>=8 && b.end-b.data<=4096,"expected M4A container");
        first=false;
        require(b.type=="ftyp"||b.type=="moov"||b.type=="mdat"||b.type=="free"||b.type=="skip"||b.type=="wide",
                "unsupported top-level M4A reference or box");
        if (b.type=="mdat") media|=b.end>b.data;
    });
    require(media,"missing local M4A audio data");
    auto [moov,moovEnd]=only(f,0,f.size(),"moov");
    auto [trak,trakEnd]=only(f,moov,moovEnd,"trak");
    auto [mdia,mdiaEnd]=only(f,trak,trakEnd,"mdia");
    auto [minf,minfEnd]=only(f,mdia,mdiaEnd,"minf");
    auto [dinf,dinfEnd]=only(f,minf,minfEnd,"dinf");
    auto [dref,drefEnd]=only(f,dinf,dinfEnd,"dref");
    std::array<unsigned char,20> ref{};
    require(drefEnd-dref==ref.size(),"external or multiple M4A data references not allowed");
    f.read(dref,ref.data(),ref.size());
    require(big(ref.data())==0 && big(ref.data()+4)==1 && big(ref.data()+8)==12
            && dd::tag(ref.data()+12,"url ") && big(ref.data()+16)==1,"M4A media must be self-contained");
    auto [stbl,stblEnd]=only(f,minf,minfEnd,"stbl");
    auto [stsd,stsdEnd]=only(f,stbl,stblEnd,"stsd");
    std::array<unsigned char,24> desc{};
    require(stsdEnd-stsd>=desc.size(),"missing M4A sample description");
    f.read(stsd,desc.data(),desc.size());
    require(big(desc.data())==0 && big(desc.data()+4)==1 && big(desc.data()+8)==stsdEnd-stsd-8
            && dd::tag(desc.data()+12,"mp4a") && desc[22]==0 && desc[23]==1,
            "M4A must have one local AAC audio description");
}
inline void verifyAdts(LocalFile& f) {
    std::array<unsigned char,7> h{};
    f.read(0,h.data(),h.size());
    const auto rateIndex=(h[2]>>2)&0xf;
    const auto channelConfig=((h[2]&1u)<<2)|(h[3]>>6);
    const auto frameLength=((h[3]&3u)<<11)|(unsigned(h[4])<<3)|(h[5]>>5);
    require(h[0]==0xff && (h[1]&0xf6u)==0xf0 && (h[2]>>6)==1
            && (rateIndex==3 || rateIndex==4) && (channelConfig==1 || channelConfig==2)
            && frameLength>((h[1]&1u)?7u:9u) && frameLength<=f.size(),
            "expected local AAC-LC ADTS stream");
}

struct Decoder {
    AudioFileID file{};
    ExtAudioFileRef ext{};
    Decoder()=default;
    Decoder(const Decoder&)=delete;
    Decoder& operator=(const Decoder&)=delete;
    ~Decoder() { if (ext) (void)::ExtAudioFileDispose(ext); if (file) (void)::AudioFileClose(file); }
};
inline rack::BackingPreview decode(const std::filesystem::path& path,std::stop_token stop) {
    dd::checkpoint(stop);
    const auto ext=extension(path);
    require(ext==".m4a" || ext==".aac","expected M4A or AAC");
    ThreadPolicy noDownload(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES,IOPOL_MATERIALIZE_DATALESS_FILES_OFF);
    LocalFile source;
    source.stop=stop; source.open(path);
    const bool adts=ext==".aac";
    if (adts) verifyAdts(source); else verifyM4a(source);
    Decoder decoder;
    const auto hint=adts?kAudioFileAAC_ADTSType:kAudioFileM4AType;
    const auto opened=::AudioFileOpenWithCallbacks(&source,&LocalFile::get,nullptr,&LocalFile::length,
                                                   nullptr,hint,&decoder.file);
    dd::checkpoint(stop);
    require(opened==noErr && decoder.file,"AAC file could not be decoded");
    UInt32 container=0, size=sizeof(container);
    require(::AudioFileGetProperty(decoder.file,kAudioFilePropertyFileFormat,&size,&container)==noErr
            && size==sizeof(container) && (container==hint || (!adts && container==kAudioFileMPEG4Type)),
            "unexpected AAC container");
    require(::ExtAudioFileWrapAudioFileID(decoder.file,false,&decoder.ext)==noErr && decoder.ext,
            "AAC decoder unavailable");
    AudioStreamBasicDescription input{};
    size=sizeof(input);
    require(::ExtAudioFileGetProperty(decoder.ext,kExtAudioFileProperty_FileDataFormat,&size,&input)==noErr
            && size==sizeof(input) && input.mFormatID==kAudioFormatMPEG4AAC
            && (input.mSampleRate==44100.0 || input.mSampleRate==48000.0)
            && (input.mChannelsPerFrame==1 || input.mChannelsPerFrame==2),
            "expected AAC-LC, mono/stereo at 44.1 or 48 kHz");
    SInt64 frames=0;
    size=sizeof(frames);
    const auto rate=static_cast<unsigned>(input.mSampleRate);
    const UInt32 channels=input.mChannelsPerFrame;
    require(::ExtAudioFileGetProperty(decoder.ext,kExtAudioFileProperty_FileLengthFrames,&size,&frames)==noErr
            && size==sizeof(frames) && frames>0 && static_cast<std::uint64_t>(frames)<=300ULL*rate
            && static_cast<std::uint64_t>(frames)<=rack::backingLimitFrames, "AAC length outside preview limits");
    AudioStreamBasicDescription output{};
    output.mSampleRate=rate; output.mFormatID=kAudioFormatLinearPCM;
    output.mFormatFlags=kAudioFormatFlagIsFloat|kAudioFormatFlagIsPacked|kAudioFormatFlagsNativeEndian;
    output.mBitsPerChannel=32; output.mChannelsPerFrame=channels;
    output.mFramesPerPacket=1; output.mBytesPerPacket=output.mBytesPerFrame=channels*sizeof(float);
    require(::ExtAudioFileSetProperty(decoder.ext,kExtAudioFileProperty_ClientDataFormat,sizeof(output),&output)==noErr,
            "AAC PCM preview unavailable");
    require((frames<2 || ::ExtAudioFileSeek(decoder.ext,frames/2)==noErr)
            && ::ExtAudioFileSeek(decoder.ext,0)==noErr,"AAC stream is not seekable");

    using Clock=std::filesystem::file_time_type::clock;
    const auto time=std::chrono::sys_seconds(std::chrono::seconds(source.initial.st_mtimespec.tv_sec))
          +std::chrono::nanoseconds(source.initial.st_mtimespec.tv_nsec);
    const auto stamp=std::chrono::time_point_cast<Clock::duration>(Clock::from_sys(time));
    const auto length=static_cast<std::uint64_t>(frames);
    const app::SourceRevision revision{source.size(),stamp,rate,32,kAudioFormatMPEG4AAC,channels,0,length};
    rack::BackingPreview preview{path,{rate,32,kAudioFormatMPEG4AAC,channels,length,revision}};
    constexpr UInt32 block=4096;
    std::array<float,block*2> pcm{};
    for (std::uint64_t start=0;start<length;) {
        dd::checkpoint(stop);
        const auto wanted=static_cast<UInt32>(std::min<std::uint64_t>(block,length-start));
        UInt32 got=wanted;
        AudioBufferList buffers{};
        buffers.mNumberBuffers=1;
        buffers.mBuffers[0]={channels,static_cast<UInt32>(wanted*channels*sizeof(float)),pcm.data()};
        const auto result=::ExtAudioFileRead(decoder.ext,&got,&buffers);
        dd::checkpoint(stop);
        require(result==noErr && got>0 && got<=wanted && buffers.mNumberBuffers==1
                && buffers.mBuffers[0].mData==pcm.data()
                && buffers.mBuffers[0].mDataByteSize>=got*channels*sizeof(float),"AAC preview decode incomplete");
        const auto add=[](rack::Envelope& env,float value) {
            require(std::isfinite(value),"non-finite AAC sample");
            const auto unit=std::clamp(value,-1.f,1.f);
            env.low=std::min(env.low,unit); env.high=std::max(env.high,unit);
        };
        for (UInt32 i=0;i<got;++i) {
            const auto bin=static_cast<std::size_t>((start+i)*rack::backingPreviewBins/length);
            add(preview.left[bin],pcm[i*channels]);
            add(preview.right[bin],pcm[i*channels+channels-1]);
        }
        start+=got;
    }
    dd::checkpoint(stop);
    source.unchanged(path);
    return preview;
}
#else
inline constexpr bool available=false;
inline rack::BackingPreview decode(const std::filesystem::path&,std::stop_token stop) {
    dd::checkpoint(stop);
    throw dd::Invalid("local AAC preview unavailable; use the existing WAV preview");
}
#endif
} // namespace apple_preview_detail

inline constexpr bool appleAacPreviewAvailable=apple_preview_detail::available;
inline bool isAppleAacPreviewPath(const std::filesystem::path& path) {
    const auto ext=apple_preview_detail::extension(path);
    return ext==".m4a" || ext==".aac";
}
// Call only from the existing explicit file-picker background job. This creates
// a waveform preview, not a playback lease, device route, conversion or output.
inline rack::BackingPreview readAppleAacPreview(const std::filesystem::path& path,std::stop_token stop={}) {
    return apple_preview_detail::decode(path,stop);
}
} // namespace voxgleam::desktop
