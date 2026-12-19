#pragma once
#include "core/recording/native_capture_destination.hpp"
#include "core/recording/raw_input_take.hpp"
#include <algorithm>
#include <array>
#include <stop_token>
#include <string>
#include <vector>

#if defined(__APPLE__) || (defined(__linux__) && defined(SYS_renameat2))
namespace voxgleam::recording::native_printed_vocal_destination {
namespace fd=native_capture_destination::detail;
namespace raw=raw_input;
class Writer;

// No public way to make evidence from WAV paths; only the publishing writer
// can pin the exact, originally held read FDs after complete group commit.
// Internal process authority only; never dispatch these descriptors outside
// the recording owner/reader. This class cannot open or modify source media.
class Evidence final {
public:
    Evidence(Evidence&&) noexcept = default;
    Evidence(const Evidence&)=delete;
    Evidence& operator=(const Evidence&)=delete;
    [[nodiscard]] bool matches(const raw::Finished& done,unsigned rate) const noexcept {
        return rate==rate_ && receiptMatches(done,rate) && done.lease==done_.lease &&
               done.firstFrame==done_.firstFrame && done.endFrame==done_.endFrame;
    }
    [[nodiscard]] unsigned rate() const noexcept { return rate_; }
    [[nodiscard]] const std::string& rawPcmSha() const noexcept { return sha_[0]; }
    [[nodiscard]] const std::string& wetPcmSha() const noexcept { return sha_[1]; }

    // Worker only, after one explicit owner claim. Bytes must still be checked
    // against the writer payload hashes and exact PCM24 format before adoption.
    // Recheck the same saved owner/view ticket again on the control thread.
    struct Candidate { std::vector<char> rawWav,wetWav; };
    [[nodiscard]] std::optional<Candidate> readForPair(std::stop_token stop={}) const noexcept try {
        if (stop.stop_requested() || !stillNamed()) return {};
        Candidate result;
        if (!read(read_[0].get(),static_cast<std::size_t>(sealed_[0].st_size),result.rawWav,stop) ||
            !read(read_[1].get(),static_cast<std::size_t>(sealed_[1].st_size),result.wetWav,stop) ||
            stop.stop_requested() || !stillNamed()) return {};
        return result;
    } catch (...) { return {}; }

private:
    friend class Writer;
    static constexpr std::array<const char*,2> names_{"raw.wav","wet.wav"};
    static bool receiptMatches(const raw::Finished& done,unsigned rate) noexcept {
        return done.lease && done.kind==raw::RecordingKind::rawAndPrintedVocal &&
            done.completion==raw::Phase::sealed && done.writer.status==TakeStatus::published &&
            (rate==44100 || rate==48000) && done.writer.frames &&
            done.endFrame>done.firstFrame && done.endFrame-done.firstFrame==done.writer.frames &&
            done.writer.frames<=std::uint64_t(rate)*app::maxSelectionSeconds;
    }
    Evidence(int parent,int directory,int rawFd,int wetFd,const struct stat& directoryIdentity,
             const struct stat& parentIdentity,std::string publishedName,
             const std::array<struct stat,2>& sealed,unsigned rate,const raw::Finished& done,
             std::array<std::string,2> sha) noexcept
        : parent_(::fcntl(parent,F_DUPFD_CLOEXEC,3)), directory_(::fcntl(directory,F_DUPFD_CLOEXEC,3)),
          read_{fd::Fd(::fcntl(rawFd,F_DUPFD_CLOEXEC,3)),fd::Fd(::fcntl(wetFd,F_DUPFD_CLOEXEC,3))},
          parentIdentity_(parentIdentity),directoryIdentity_(directoryIdentity),publishedName_(std::move(publishedName)),
          sealed_(sealed),rate_(rate),done_(done),sha_(std::move(sha)) {}
    [[nodiscard]] bool stillNamed() const noexcept {
        struct stat parent{}, group{}, namedDirectory{};
        if (!parent_ || !fd::privateDirectory(parent_.get(),parent) || !fd::same(parent,parentIdentity_) ||
            !directory_ || !fd::privateDirectory(directory_.get(),group) || !fd::same(group,directoryIdentity_) ||
            ::fstatat(parent_.get(),publishedName_.c_str(),&namedDirectory,AT_SYMLINK_NOFOLLOW)!=0 ||
            !fd::same(group,namedDirectory) || fd::same(sealed_[0],sealed_[1])) return false;
        for (unsigned i=0;i<read_.size();++i) {
            const int input=read_[i].get();
            const int flags=input<0? -1 : ::fcntl(input,F_GETFL);
            struct stat held{},named{};
            const auto pcm=done_.writer.frames*3*(i+1);
            if (flags<0 || (flags&O_ACCMODE)!=O_RDONLY || ::fstat(input,&held)!=0 || !S_ISREG(held.st_mode) ||
                held.st_dev!=group.st_dev || held.st_uid!=::geteuid() || held.st_nlink!=1 ||
                (held.st_mode&07777)!=0600 || !fd::noExternalAcl(input) || held.st_size<0 ||
                static_cast<std::uint64_t>(held.st_size)!=44+pcm+(pcm&1) || !fd::sameWrittenFile(held,sealed_[i]) ||
                ::fstatat(directory_.get(),names_[i],&named,AT_SYMLINK_NOFOLLOW)!=0 ||
                !fd::sameWrittenFile(held,named)) return false;
        }
        return true;
    }
    static bool read(int input,std::size_t size,std::vector<char>& out,std::stop_token stop) {
        if (stop.stop_requested()) return false;
        out.resize(size);
        for (std::size_t n=0;n<size;) {
            if (stop.stop_requested()) return false;
            const auto got=::pread(input,out.data()+n,std::min<std::size_t>(65536,size-n),static_cast<off_t>(n));
            if (got<0 && errno==EINTR) continue;
            if (got<=0) return false;
            n+=static_cast<std::size_t>(got);
        }
        return true;
    }
    fd::Fd parent_,directory_;
    std::array<fd::Fd,2> read_;
    struct stat parentIdentity_{},directoryIdentity_{};
    std::string publishedName_;
    std::array<struct stat,2> sealed_;
    unsigned rate_;
    raw::Finished done_;
    std::array<std::string,2> sha_;
};
}
#endif
