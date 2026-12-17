#pragma once
#include "core/recording/native_capture_destination.hpp"
#include "core/recording/raw_input_take.hpp"

#if defined(__APPLE__) || (defined(__linux__) && defined(SYS_renameat2))
namespace voxgleam::recording::raw_producer_proof {
namespace fd = native_capture_destination::detail;

struct Stop {
    raw_input::Id lease{};
    raw_input::Drain drain{};
    raw_input::Phase phase{};
    std::uint64_t firstFrame{}, endFrame{};
    bool permissionCurrent{};
    std::uint64_t clippedRaw{}; // writer-serializer observation, not recoverable from packed PCM
};
struct Evidence {
    fd::Fd directory, readonly;
    raw_input::Finished done;
    unsigned rate{};
    std::string pcmSha;
};

// Prototype only: one serialized non-realtime writer. The owner has
// exclusively created its own staging directory under a held private parent.
// Owner handles failed staging cleanup. No descriptor is opened via final path.
class Writer final {
public:
    Writer(const Writer&) = delete;
    Writer& operator=(const Writer&) = delete;

    [[nodiscard]] static std::unique_ptr<Writer> begin(
            int parent, std::string staging, std::string final, raw_input::Id lease,
            unsigned rate) noexcept try {
        if (parent < 0 || !lease || (rate != 44100 && rate != 48000) ||
            !leaf(staging) || !staging.starts_with(".voxgleam-pending-") ||
            !leaf(final) || final.front() == '.') return {};
        auto self = std::unique_ptr<Writer>(new Writer(parent,std::move(staging),std::move(final),lease,rate));
        if (!self->parent_ || !fd::privateDirectory(self->parent_.get(),self->parentIdentity_)) return {};
        self->directory_.reset(::openat(self->parent_.get(),self->staging_.c_str(),
                                       O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC));
        if (!self->directory_ || !fd::privateDirectory(self->directory_.get(),self->dirIdentity_) ||
            !self->stillDirectory(self->staging_)) return {};
        self->output_.reset(::openat(self->directory_.get(),filename,
                                    O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600));
        if (!self->output_ || ::fstat(self->output_.get(),&self->fileIdentity_) != 0 ||
            !S_ISREG(self->fileIdentity_.st_mode) || self->fileIdentity_.st_size != 0 ||
            self->fileIdentity_.st_nlink != 1 || self->fileIdentity_.st_uid != ::geteuid() ||
            (self->fileIdentity_.st_mode&07777) != 0600 || !fd::noExternalAcl(self->output_.get())) return {};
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

    // Receive the exact PCM bytes from the existing serializer (not floats).
    // Digest only successful writes; any failed interval poisons this take.
    bool append(std::span<const char> pcm) noexcept {
        if (closed_ || failed_) return false;
        if (pcm.empty() || pcm.size()%3 ||
            pcm.size()/3 > std::uint64_t(rate_)*app::maxSelectionSeconds-frames_ ||
            !write(pcm)) {
            failed_ = true;
            return false;
        }
        hash_.update(pcm);
        frames_ += pcm.size()/3;
        return true;
    }

    // Once only. Renames the original staging object, never copies or
    // overwrites. After a successful rename but failed verification, leave
    // the file in place without an import receipt. No crash-durability claim.
    [[nodiscard]] std::optional<Evidence> publish(Stop stop) noexcept try {
        if (closed_) return {};
        closed_ = true;
        if (failed_ || !frames_ || stop.lease != lease_ ||
            stop.drain != raw_input::Drain::closedAndDrained || stop.phase != raw_input::Phase::sealed ||
            !stop.permissionCurrent || stop.endFrame < stop.firstFrame ||
            stop.endFrame-stop.firstFrame != frames_ || stop.clippedRaw>frames_ || !stillDirectory(staging_)) return {};
        const auto pcmBytes = static_cast<std::uint32_t>(frames_*3);
        const char pad = 0;
        if ((pcmBytes&1) && !write({&pad,1})) return {};
        const auto bytes = header(pcmBytes);
        if (::lseek(output_.get(),0,SEEK_SET) != 0 || !write(bytes)) return {};
        int synced{};
        do { synced=::fsync(output_.get()); } while (synced<0 && errno==EINTR);
        struct stat written{};
        if (synced!=0 || ::fstat(output_.get(),&written)!=0 ||
            !fd::same(fileIdentity_,written) || written.st_size!=static_cast<off_t>(44+pcmBytes+(pcmBytes&1)) ||
            !stillFile(written) || !output_.close() || !stillFile(written) || !stillDirectory(staging_)) return {};
        auto sha = hash_.digest();
#if defined(__APPLE__)
        const auto moved = ::renameatx_np(parent_.get(),staging_.c_str(),parent_.get(),final_.c_str(),RENAME_EXCL);
#else
        const auto moved = ::syscall(SYS_renameat2,parent_.get(),staging_.c_str(),
                                     parent_.get(),final_.c_str(),RENAME_NOREPLACE);
#endif
        if (moved != 0 || !stillDirectory(final_) || !stillFile(written)) return {};
        return Evidence{std::move(directory_),std::move(read_),
            {lease_,raw_input::Phase::sealed,{TakeStatus::published,frames_,{stop.clippedRaw,0,0,0}},stop.firstFrame,stop.endFrame},
            rate_,std::move(sha)};
    } catch (...) { return {}; }

private:
    static constexpr char filename[] = "raw.wav";
    Writer(int p, std::string s, std::string f, raw_input::Id lease, unsigned rate) noexcept
        : parent_(::fcntl(p,F_DUPFD_CLOEXEC,3)), staging_(std::move(s)), final_(std::move(f)), lease_(lease),rate_(rate) {}
    [[nodiscard]] static bool leaf(const std::string& n) noexcept {
        return !n.empty() && n.size()<=128 && n!="." && n!=".." &&
               n.find('/')==std::string::npos && n.find('\0')==std::string::npos;
    }
    [[nodiscard]] bool stillDirectory(const std::string& name) const noexcept {
        struct stat p{},d{},named{};
        return fd::privateDirectory(parent_.get(),p) && fd::same(p,parentIdentity_) &&
               fd::privateDirectory(directory_.get(),d) && fd::same(d,dirIdentity_) &&
               ::fstatat(parent_.get(),name.c_str(),&named,AT_SYMLINK_NOFOLLOW)==0 && fd::same(d,named);
    }
    [[nodiscard]] bool stillFile(const struct stat& expected) const noexcept {
        struct stat held{},named{};
        return ::fstat(read_.get(),&held)==0 && held.st_nlink==1 && fd::sameWrittenFile(held,expected) &&
               ::fstatat(directory_.get(),filename,&named,AT_SYMLINK_NOFOLLOW)==0 &&
               fd::sameWrittenFile(held,named);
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
    struct stat parentIdentity_{},dirIdentity_{},fileIdentity_{};
    std::string staging_,final_;
    raw_input::Id lease_;
    unsigned rate_;
    recovery::Sha256 hash_;
    std::uint64_t frames_{};
    bool closed_{},failed_{};
};
}
#endif
