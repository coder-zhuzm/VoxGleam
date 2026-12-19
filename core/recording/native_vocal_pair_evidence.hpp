#pragma once
#include "core/recording/checkpoint_sha256.hpp"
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

    // Metadata-only evidence. It has no path, descriptor or public identity
    // getter and cannot read or prove the role of the candidate. This is
    // native same-object exclusion, not identity based on audio similarity.
    class ObjectExclusion final {
    public:
        [[nodiscard]] bool distinct(std::uint64_t volume,std::uint64_t inode) const noexcept {
            if(!volume || !inode) return false;
            for(const auto& id:sealed_)
                if(!id[0] || !id[1] || (volume==id[0] && inode==id[1])) return false;
            return true;
        }
    private:
        friend class Evidence;
        using NativeId=std::array<std::uint64_t,2>;
        explicit ObjectExclusion(std::array<NativeId,2> ids) noexcept :sealed_(ids) {}
        std::array<NativeId,2> sealed_;
    };
    struct BackingReviewRead {Candidate audio;ObjectExclusion objects;};

    // Optional worker seam: both same-original descriptors must still match
    // the published name and writer PCM. Try neither a saved path nor a new
    // directory after failure. The returned IDs are copy-only metadata.
    [[nodiscard]] std::optional<BackingReviewRead> readForBackingReview(
            const raw::Finished& done,unsigned rate,std::stop_token stop={}) const noexcept try {
        if(!matches(done,rate) || stop.stop_requested()) return {};
        auto bytes=readForPair(stop);
        if(!bytes || !verifiedPcm(bytes->rawWav,0,stop) || !verifiedPcm(bytes->wetWav,1,stop) ||
           stop.stop_requested() || !stillNamed()) return {};
        std::array<ObjectExclusion::NativeId,2> ids{};
        for(unsigned i=0;i<ids.size();++i) {
            ids[i]={static_cast<std::uint64_t>(sealed_[i].st_dev),static_cast<std::uint64_t>(sealed_[i].st_ino)};
            if(!ids[i][0] || !ids[i][1]) return {};
        }
        return BackingReviewRead{std::move(*bytes),ObjectExclusion(ids)};
    } catch(...) {return {};}

private:
    [[nodiscard]] bool verifiedPcm(std::span<const char> bytes,unsigned lane,std::stop_token stop) const {
        const auto channels=lane+1;
        const auto n=static_cast<std::size_t>(done_.writer.frames)*3u*channels;
        const auto header=pcm24::header(rate_,channels,static_cast<std::uint32_t>(n));
        if(stop.stop_requested() || bytes.size()!=header.size()+n+(n&1u) ||
           ((n&1u) && bytes.back()!=0) || !std::equal(header.begin(),header.end(),bytes.begin()))
            return false;
        recovery::Sha256 digest;
        auto pcm=bytes.subspan(header.size(),n);
        while(!pcm.empty()) {
            if(stop.stop_requested()) return false;
            const auto part=pcm.first(std::min<std::size_t>(pcm.size(),65536));
            digest.update(part);pcm=pcm.subspan(part.size());
        }
        return !stop.stop_requested() && digest.digest()==sha_[lane];
    }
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
