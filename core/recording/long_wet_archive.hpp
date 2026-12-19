#pragma once
#include "core/recording/native_printed_vocal_destination.hpp"
#include <stop_token>

#if defined(__APPLE__) || (defined(__linux__) && defined(SYS_renameat2))
namespace voxgleam::recording::native_printed_vocal_destination {

struct LongWetDestination {
    std::uint64_t revision{}; // live chooser generation, never a saved path
    int directory{-1};        // exact, explicitly chosen, private local parent
    fs::path path;            // new, absolute WAV name under that same parent
    bool explicitlyChosen{};
};
enum class LongWetStatus { saved,cancelled,stale,invalidDestination,exists,sourceChanged,failed };

// Owns the exact producer, not a path to (or reopened copy of) its files.
// Owner binds before passing that same writer to the same raw::Take lease.
// Seal only on that owner's positive close, BEFORE any bounded takeEvidence()
// transfer. Thereafter only reads the archived writer; no audio/GUI callback.
// Neither hash check is an identity substitute: require original private
// parent/group and both original writer-held read FDs AND written PCM hashes.
class LongWetArchive final {
    struct Stage final {
        explicit Stage(int p):parent(p) {}
        Stage(const Stage&)=delete;
        ~Stage() {
            if (owned && nodeStillOurs()) (void)::unlinkat(parent,name.c_str(),0);
        }
        bool create() {
            constexpr char hex[]="0123456789abcdef";
            std::random_device random;
            for(unsigned trial=0;trial<8;++trial) {
                name=".voxgleam-wet-pending-";
                for(unsigned i=0;i<4;++i) {
                    auto v=static_cast<std::uint32_t>(random());
                    for(unsigned j=0;j<8;++j) {name+=hex[v&15];v>>=4;}
                }
                out.reset(::openat(parent,name.c_str(),O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600));
                if(out) {
                    owned=::fstat(out.get(),&created)==0;
                    return owned && Writer::privateLane(out.get(),created) && nodeStillOurs();
                }
                if(errno!=EEXIST) return false;
            }
            return false;
        }
        bool nodeStillOurs() const noexcept {
            struct stat named{};
            return owned && ::fstatat(parent,name.c_str(),&named,AT_SYMLINK_NOFOLLOW)==0 && fd::same(created,named);
        }
        bool complete(std::uint64_t expected) const noexcept {
            struct stat held{},named{};
            return ::fstat(out.get(),&held)==0 && fd::same(held,created) &&
                Writer::privateLane(out.get(),held) && std::uint64_t(held.st_size)==expected &&
                ::fstatat(parent,name.c_str(),&named,AT_SYMLINK_NOFOLLOW)==0 && fd::sameWrittenFile(held,named);
        }
        int parent;
        fd::Fd out;
        struct stat created{};
        std::string name;
        bool owned{};
    };
public:
    LongWetArchive(const LongWetArchive&)=delete;
    LongWetArchive& operator=(const LongWetArchive&)=delete;
    LongWetArchive(LongWetArchive&&) noexcept=default;
    LongWetArchive& operator=(LongWetArchive&&) noexcept=default;
    static constexpr std::size_t blockBytes=64*1024;
    [[nodiscard]] static std::optional<LongWetArchive> bind(std::shared_ptr<Writer> w,
                                                            std::uint64_t lease) noexcept {
        if(!w || !lease || w->closed_ || w->failed_ || w->publishedFrames_ ||
           w->lanes_[0].frames || w->lanes_[1].frames || !w->stillDirectory(w->staging_)) return {};
        return LongWetArchive{std::move(w),lease};
    }
    [[nodiscard]] bool seal(const raw::Finished& d) noexcept {
        if(!writer_ || used_) return false;
        used_=true; // one close receipt only; failed or stale close cannot be retried
        const auto n=d.writer.frames;
        if(d.lease!=lease_ || d.kind!=raw::RecordingKind::rawAndPrintedVocal ||
           d.completion!=raw::Phase::sealed || d.writer.status!=TakeStatus::published ||
           !writer_->closed_ || writer_->failed_ || !n || n!=writer_->publishedFrames_ ||
           n>Writer::maxFrames || d.endFrame<=d.firstFrame || d.endFrame-d.firstFrame!=n) return false;
        frames_=n;
        if(!sourceStillNamed()) {frames_=0;return false;}
        return true;
    }
    [[nodiscard]] std::uint64_t frames() const noexcept {return writer_ ? frames_:0;}
    [[nodiscard]] unsigned rate() const noexcept {return frames()?writer_->rate_:0;}

    // Host with one serialized current selection/intent may use this overload.
    // For concurrent invalidation, use saveGuarded below instead.
    template<class Current>
    [[nodiscard]] LongWetStatus save(const LongWetDestination& d,Current&& current,
                                     std::stop_token stop={}) const noexcept {
        return saveGuarded(d,current,[&](auto&& commit){
            return current()?commit():LongWetStatus::stale;
        },stop);
    }
    // Worker only. current() checks live source/view/chooser generations,
    // not a copy of the approved intent. commitWhileCurrent must synchronously
    // verify that same state, then run the supplied no-argument closure once
    // on THIS thread while holding the host's retirement/publish ordering
    // guard. Do not retain it. Never return saved without invoking it.
    // Ordinary user-private local folder model (not a hostile same-UID
    // writer), no RF64, normalization, backing, app-wide captures, or tails.
    template<class Current,class CommitWhileCurrent>
    [[nodiscard]] LongWetStatus saveGuarded(const LongWetDestination& d,Current&& current,
            CommitWhileCurrent&& commitWhileCurrent,std::stop_token stop={}) const noexcept try {
        using S=LongWetStatus;
        if(stop.stop_requested() || !d.explicitlyChosen) return S::cancelled;
        if(!frames() || !current()) return S::stale;
        if(!d.revision || d.directory<0 || !validName(d.path)) return S::invalidDestination;
        fd::Fd parent(::fcntl(d.directory,F_DUPFD_CLOEXEC,3));
        struct stat identity{};
        if(!parent || !fd::privateDirectory(parent.get(),identity) ||
           fd::same(identity,writer_->dirIdentity_)) return S::invalidDestination;
        const auto target=d.path.filename().native();
        const auto parentPath=d.path.parent_path();
        const auto folderCurrent=[&] {
            struct stat held{},named{};
            auto resolved=Writer::openAbsolute(parentPath);
            return resolved && fd::privateDirectory(parent.get(),held) && fd::same(held,identity) &&
                fd::privateDirectory(resolved.get(),named) && fd::same(named,identity);
        };
        if(!folderCurrent()) return S::invalidDestination;
        if(!sourceStillNamed()) return S::sourceChanged;
        struct stat found{};
        if(::fstatat(parent.get(),target.c_str(),&found,AT_SYMLINK_NOFOLLOW)==0) return S::exists;
        if(errno!=ENOENT) return S::invalidDestination;
        Stage stage(parent.get());
        if(!stage.create()) return S::failed;
        std::array<char,blockBytes> buf;
        // Authenticate the dry partner too, but never emit it. Wet is copied
        // as exactly the PCM24 octets whose hash is checked (no second pass
        // over unverified media or intermediate full-duration allocation).
        for(unsigned i=0;i<2;++i) {
            const auto n=frames_*3u*(i+1u);
            const auto h=pcm24::header(writer_->rate_,i+1,static_cast<std::uint32_t>(n));
            const int in=writer_->lanes_[i].read.get();
            if(!Writer::sameHeader(in,h)) return S::sourceChanged;
            if(i && !Writer::write(stage.out.get(),h)) return S::failed;
            recovery::Sha256 digest;
            for(std::uint64_t off=0;off<n;) {
                if(stop.stop_requested()) return S::cancelled;
                if(!current()) return S::stale;
                auto part=std::span<char>(buf).first(static_cast<std::size_t>(std::min<std::uint64_t>(buf.size(),n-off)));
                if(!readExact(in,44+off,part)) return S::sourceChanged;
                digest.update(part);
                if(i && !Writer::write(stage.out.get(),part)) return S::failed;
                off+=part.size();
            }
            if(digest.digest()!=writer_->lanes_[i].pcm.digest()) return S::sourceChanged;
            if(n&1u) {
                char pad{};
                if(!readExact(in,44+n,{&pad,1}) || pad!=0) return S::sourceChanged;
            }
        }
        if(stop.stop_requested()) return S::cancelled;
        if(!current()) return S::stale;
        if(!Writer::sync(stage.out.get())) return S::failed;
        bool invoked=false;
        S actual=S::stale;
        auto commit=[&]() -> S {
            if(invoked) return actual;
            invoked=true;
            if(stop.stop_requested()) return actual=S::cancelled;
            if(!sourceStillNamed()) return actual=S::sourceChanged;
            if(!folderCurrent()) return actual=S::invalidDestination;
            if(!stage.complete(44+6*frames_)) return actual=S::failed;
#if defined(__APPLE__)
            const auto rc=::renameatx_np(parent.get(),stage.name.c_str(),parent.get(),target.c_str(),RENAME_EXCL);
#else
            const auto rc=::syscall(SYS_renameat2,parent.get(),stage.name.c_str(),parent.get(),target.c_str(),RENAME_NOREPLACE);
#endif
            if(rc!=0) return actual=((errno==EEXIST || errno==ENOTEMPTY)?S::exists:S::failed);
            stage.owned=false;
            return actual=S::saved;
        };
        S gate=S::failed;
        try { gate=commitWhileCurrent(commit); } catch(...) {return invoked?actual:S::failed;}
        return invoked?actual:(gate==S::saved?S::stale:gate);
    } catch(...) {return LongWetStatus::failed;}
private:
    LongWetArchive(std::shared_ptr<Writer> w,std::uint64_t l) noexcept:writer_(std::move(w)),lease_(l) {}
    static bool validName(const fs::path& path) {
        const auto name=path.filename().native(), ext=path.extension().native();
        if(!path.is_absolute() || path!=path.lexically_normal() || name.empty() || name.size()>255 ||
            name.front()=='.' || ext.size()!=4 || ext[0]!='.' ||
           (ext[1]!='w' && ext[1]!='W') || (ext[2]!='a' && ext[2]!='A') || (ext[3]!='v' && ext[3]!='V') ||
           path.native().find('\0')!=std::string::npos) return false;
        return std::none_of(name.begin(),name.end(),[](unsigned char c){
            return c<32 || c==127 || std::strchr(":\\<>|\"?*",c)!=nullptr;
        });
    }
    bool sourceStillNamed() const noexcept {
        auto& w=*writer_;
        if(!w.stillDirectory(w.final_) || fd::same(w.sealed_[0],w.sealed_[1])) return false;
        for(unsigned i=0;i<2;++i) {
            const auto bytes=frames_*3*(i+1);
            const int flags=::fcntl(w.lanes_[i].read.get(),F_GETFL);
            if(flags<0 || (flags&O_ACCMODE)!=O_RDONLY || w.sealed_[i].st_dev!=w.dirIdentity_.st_dev ||
               w.sealed_[i].st_size<0 || std::uint64_t(w.sealed_[i].st_size)!=44+bytes+(bytes&1u) ||
               !w.sameNamedLane(i,w.sealed_[i])) return false;
        }
        return true;
    }
    static bool readExact(int f,std::uint64_t off,std::span<char> bytes) noexcept {
        while(!bytes.empty()) {
            auto n=::pread(f,bytes.data(),bytes.size(),static_cast<off_t>(off));
            if(n<0 && errno==EINTR) continue;
            if(n<=0) return false;
            off+=static_cast<std::uint64_t>(n);
            bytes=bytes.subspan(static_cast<std::size_t>(n));
        }
        return true;
    }
    std::shared_ptr<Writer> writer_;
    std::uint64_t lease_{},frames_{};
    bool used_{};
};
} // namespace voxgleam::recording::native_printed_vocal_destination
#endif
