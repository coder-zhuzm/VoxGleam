#pragma once
#include "core/recording/native_capture_destination.hpp"
#include "core/recording/stem_take.hpp"
#include <filesystem>

#if defined(__APPLE__) || (defined(__linux__) && defined(SYS_renameat2))
namespace voxgleam::recording::native_raw_identity {
namespace fd = native_capture_destination::detail;
namespace fs = std::filesystem;

// Positive result only, not an authorization claim or pathname. Host also
// requires the corresponding Finished receipt, app intent and current view.
struct Evidence {
    fd::Fd directory, readonly;
    unsigned rate{};
    std::uint64_t frames{};
    std::string pcmSha;
};

// Borrowed exact directory descriptor from a new explicit chooser result.
// Used only on an already approved Record action. No fallback to a pathname.
struct FolderGrant {
    int directory{-1};
    bool explicitlyChosen{};
};

// Opt-in raw-only sink; never placed on the audio callback. StemTake owns the
// quantization, queue, stop/close proof and sole invocation of publishRaw.
class Writer final : public RawTakeSink {
public:
    Writer(const Writer&) = delete;
    Writer& operator=(const Writer&) = delete;
    ~Writer() override { abandon(); }

    [[nodiscard]] std::optional<Evidence> takeEvidence() noexcept {
        if(!evidence_ || !stillDirectory(final_) || !stillFile(publishedFile_)) {
            evidence_.reset();
            return {};
        }
        return std::exchange(evidence_,std::nullopt);
    }

    [[nodiscard]] static std::shared_ptr<Writer> begin(
            FolderGrant review, const fs::path& destination, unsigned rate) noexcept try {
        if (!review.explicitlyChosen || review.directory < 0 || (rate != 44100 && rate != 48000) ||
            !destination.is_absolute() || destination!=destination.lexically_normal() ||
            !destination.has_filename()) return {};
        const auto name=destination.filename().native();
        const auto parent=destination.parent_path();
        if (!leaf(name) || name.front()=='.' || parent!=fs::canonical(parent)) return {};
        auto self=std::shared_ptr<Writer>(new Writer(review.directory,parent,name,rate));
        if (!self->parent_ || !fd::privateDirectory(self->parent_.get(),self->parentIdentity_) ||
            !self->stillParent() || !self->unusedTarget()) return {};
        if(!self->makePrivateStage()) return {};
        self->output_.reset(::openat(self->directory_.get(),filename,
                                    O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600));
        if (!self->output_ || ::fstat(self->output_.get(),&self->fileIdentity_) != 0 ||
            !S_ISREG(self->fileIdentity_.st_mode) || self->fileIdentity_.st_size != 0 ||
            self->fileIdentity_.st_nlink != 1 || self->fileIdentity_.st_uid != ::geteuid() ||
            !privateFile(self->fileIdentity_,self->output_.get())) return {};
        // Acquire read-only access through the same exclusive directory while
        // BOTH descriptors remain held. Compare to the actual writer-owned fd,
        // not to a lstat of a supplied/remembered pathname.
        self->read_.reset(::openat(self->directory_.get(),filename,
                                   O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC|O_NOCTTY));
        struct stat readStat{};
        if (!self->read_ || ::fstat(self->read_.get(),&readStat) != 0 ||
            !fd::sameWrittenFile(readStat,self->fileIdentity_)) return {};
        const auto empty = self->header(0);
        if (!self->write({empty.data(),empty.size()})) return {};
        return self;
    } catch (...) { return {}; }

private:
    bool appendPacked(std::span<const char> pcm) noexcept override {
        if (closed_ || failed_) return false;
        if (pcm.empty() || pcm.size()%3 ||
            pcm.size()/3 > (std::numeric_limits<std::uint32_t>::max()-37u)/3u-frames_ ||
            !write(pcm)) { failed_=true; return false; }
        frames_+=pcm.size()/3;
        // Long raw recordings remain saveable; only the bounded Analysis
        // handoff becomes unavailable, without truncating audio or metadata.
        if (frames_>std::uint64_t(rate_)*app::maxSelectionSeconds) eligible_=false;
        if (eligible_) hash_.update(pcm);
        return true;
    }

    TakeStatus publishRaw(std::uint64_t frames) noexcept override try {
        if (closed_ || failed_ || !frames_ || frames_!=frames || !stillDirectory(staging_))
            return TakeStatus::publishFailed;
        closed_=true;
        const auto pcmBytes=static_cast<std::uint32_t>(frames_*3);
        const char pad=0;
        if ((pcmBytes&1) && !write({&pad,1})) return TakeStatus::writeFailed;
        const auto bytes=header(pcmBytes);
        if (::lseek(output_.get(),0,SEEK_SET)!=0 || !write(bytes)) return TakeStatus::writeFailed;
        int synced{};
        do { synced=::fsync(output_.get()); } while (synced<0 && errno==EINTR);
        struct stat written{};
        if (synced!=0 || ::fstat(output_.get(),&written)!=0 ||
            !fd::same(fileIdentity_,written) || !privateFile(written,output_.get()) || written.st_size!=static_cast<off_t>(44+pcmBytes+(pcmBytes&1)) ||
            !stillFile(written) || !output_.close() || !stillFile(written) || !stillDirectory(staging_))
            return TakeStatus::publishFailed;
        struct stat held{};
        fd::Fd retained(eligible_?::fcntl(directory_.get(),F_DUPFD_CLOEXEC,3):-1);
        std::string sha;
        if(retained) sha=hash_.digest();
#if defined(__APPLE__)
        const auto moved=::renameatx_np(parent_.get(),staging_.c_str(),parent_.get(),final_.c_str(),RENAME_EXCL);
#else
        const auto moved=::syscall(SYS_renameat2,parent_.get(),staging_.c_str(),
                                   parent_.get(),final_.c_str(),RENAME_NOREPLACE);
#endif
        if(moved!=0) return (errno==EEXIST || errno==ENOTEMPTY)?TakeStatus::destinationExists:TakeStatus::publishFailed;
        ownsStage_=false; // committed once; never undo/overwrite a published take.
        if(!stillDirectory(final_) || !stillFile(written) ||
           ::fstat(directory_.get(),&held)!=0 || !fd::same(held,dirIdentity_))
            return TakeStatus::publishFailed;
        publishedFile_=written;
        if(retained) evidence_.emplace(Evidence{std::move(retained),std::move(read_),rate_,frames_,std::move(sha)});
        return TakeStatus::published;
    } catch (...) { return TakeStatus::publishFailed; }

    void abandon() noexcept override {
        closed_=true;
        (void)output_.close();
        (void)read_.close();
        if(!ownsStage_) return;
        ownsStage_=false;
        struct stat d{},named{};
        if(!directory_ || ::fstat(directory_.get(),&d)!=0 || !fd::same(d,dirIdentity_) ||
           ::fstatat(parent_.get(),staging_.c_str(),&named,AT_SYMLINK_NOFOLLOW)!=0 || !fd::same(d,named)) return;
        struct stat raw{};
        if(fileIdentity_.st_ino && ::fstatat(directory_.get(),filename,&raw,AT_SYMLINK_NOFOLLOW)==0 &&
           fd::same(raw,fileIdentity_)) (void)::unlinkat(directory_.get(),filename,0);
        (void)::unlinkat(parent_.get(),staging_.c_str(),AT_REMOVEDIR);
    }
    [[nodiscard]] bool makePrivateStage() {
        constexpr char hex[]="0123456789abcdef";
        std::random_device rng;
        for(unsigned attempt=0;attempt<8;++attempt) {
            staging_=".voxgleam-pending-";
            for(unsigned n=0;n<32;++n) staging_+=hex[rng()&15u];
            if(::mkdirat(parent_.get(),staging_.c_str(),0700)!=0) {
                if(errno==EEXIST) continue;
                return false;
            }
            struct stat created{};
            if(::fstatat(parent_.get(),staging_.c_str(),&created,AT_SYMLINK_NOFOLLOW)!=0 ||
               !S_ISDIR(created.st_mode) || created.st_uid!=::geteuid()) return false;
            directory_.reset(::openat(parent_.get(),staging_.c_str(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC));
            if(!directory_ || ::fstat(directory_.get(),&dirIdentity_)!=0 || !fd::same(created,dirIdentity_)) return false;
            ownsStage_=true;
            return stillDirectory(staging_);
        }
        return false;
    }
    static constexpr char filename[]="raw.wav";
    Writer(int p,fs::path parentPath,std::string final,unsigned rate) noexcept
        : parent_(::fcntl(p,F_DUPFD_CLOEXEC,3)),parentPath_(std::move(parentPath)),final_(std::move(final)),rate_(rate) {}
    [[nodiscard]] bool unusedTarget() const noexcept {
        struct stat st{};
        return ::fstatat(parent_.get(),final_.c_str(),&st,AT_SYMLINK_NOFOLLOW)!=0 && errno==ENOENT;
    }
    [[nodiscard]] bool stillParent() const noexcept {
        struct stat p{},named{};
        return fd::privateDirectory(parent_.get(),p) && fd::same(p,parentIdentity_) &&
               ::lstat(parentPath_.c_str(),&named)==0 && fd::same(named,p);
    }
    [[nodiscard]] static bool leaf(const std::string& n) noexcept {
        return !n.empty() && n.size()<=128 && n!="." && n!=".." &&
               n.find('/')==std::string::npos && n.find('\0')==std::string::npos;
    }
    [[nodiscard]] bool stillDirectory(const std::string& name) const noexcept {
        struct stat d{},named{};
        return stillParent() &&
               fd::privateDirectory(directory_.get(),d) && fd::same(d,dirIdentity_) &&
               ::fstatat(parent_.get(),name.c_str(),&named,AT_SYMLINK_NOFOLLOW)==0 && fd::same(d,named);
    }
    [[nodiscard]] bool stillFile(const struct stat& expected) const noexcept {
        struct stat held{},named{};
        const int source=evidence_?evidence_->readonly.get():read_.get();
        return ::fstat(source,&held)==0 && privateFile(held,source) && fd::sameWrittenFile(held,expected) &&
               ::fstatat(directory_.get(),filename,&named,AT_SYMLINK_NOFOLLOW)==0 &&
               fd::sameWrittenFile(held,named);
    }
    [[nodiscard]] static bool privateFile(const struct stat& f,int handle) noexcept {
        return S_ISREG(f.st_mode) && f.st_nlink==1 && f.st_uid==::geteuid() &&
               (f.st_mode&07777)==0600 && fd::noExternalAcl(handle);
    }
    bool write(std::span<const char> bytes) noexcept {
        while (!bytes.empty()) {
            const auto n=::write(output_.get(),bytes.data(),bytes.size());
            if (n<0 && errno==EINTR) continue;
            if (n<=0) return false;
            bytes=bytes.subspan(static_cast<std::size_t>(n));
        }
        return true;
    }
    [[nodiscard]] std::array<char,44> header(std::uint32_t n) const noexcept {
        std::array<char,44> b{};
        auto text=[&](unsigned where,std::string_view s) { std::copy(s.begin(),s.end(),b.begin()+where); };
        auto code=[&](unsigned where,unsigned width,std::uint32_t v) {
            for(unsigned i=0;i<width;++i) b[where+i]=static_cast<char>((v>>(8*i))&255);
        };
        text(0,"RIFF");code(4,4,36+n+(n&1));text(8,"WAVEfmt ");code(16,4,16);
        code(20,2,1);code(22,2,1);code(24,4,rate_);code(28,4,rate_*3);code(32,2,3);
        code(34,2,24);text(36,"data");code(40,4,n);
        return b;
    }
    fd::Fd parent_,directory_,output_,read_;
    struct stat parentIdentity_{},dirIdentity_{},fileIdentity_{},publishedFile_{};
    fs::path parentPath_;
    std::string staging_,final_;
    unsigned rate_;
    recovery::Sha256 hash_;
    std::uint64_t frames_{};
    std::optional<Evidence> evidence_;
    bool closed_{},failed_{},ownsStage_{},eligible_{true};
};
}
#endif
