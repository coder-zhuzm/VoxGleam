#pragma once

#include "core/recording/native_rate_capture.hpp"
#include <array>
#include <cerrno>
#include <cstring>
#include <optional>
#include <ostream>
#include <random>
#include <streambuf>
#include <utility>
#if defined(__APPLE__) || defined(__linux__)
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#if defined(__APPLE__)
#include <stdio.h>
#include <sys/acl.h>
#include <sys/mount.h>
#elif defined(__linux__)
#include <linux/fs.h>
#include <sys/syscall.h>
#include <sys/vfs.h>
#endif

namespace voxgleam::recording::native_capture_destination {
namespace native=native_rate_capture;

// A trusted host must get this descriptor at the exact explicit chooser
// completion. A pathname, a remembered location, or an active workbench is
// not proof. Borrowed only here; the lease keeps its own close-on-exec handle.
struct ChooserReview {
    native::Id revision{};
    int directory{-1};
    bool explicitlyChosen{};
};
enum class OptIn { disabled, trustedPrivateDirectory };
enum class Result { saved, unsupported, stale, unsafe, exists, failed };

namespace detail {
#if defined(__APPLE__) || (defined(__linux__) && defined(SYS_renameat2))
inline constexpr bool supported=true;
class Fd {
public:
    explicit Fd(int fd=-1) noexcept : fd_(fd) {}
    ~Fd() { if (fd_>=0) (void)::close(fd_); }
    Fd(Fd&& x) noexcept : fd_(std::exchange(x.fd_,-1)) {}
    Fd(const Fd&)=delete;
    Fd& operator=(const Fd&)=delete;
    [[nodiscard]] int get() const noexcept { return fd_; }
    explicit operator bool() const noexcept { return fd_>=0; }
    bool close() noexcept { return fd_>=0 && ::close(std::exchange(fd_,-1))==0; }
    void reset(int replacement) noexcept { (void)close(); fd_=replacement; }
private:
    int fd_;
};

inline bool same(const struct stat& a,const struct stat& b) noexcept {
    return a.st_dev==b.st_dev && a.st_ino==b.st_ino && a.st_uid==b.st_uid &&
           (a.st_mode&S_IFMT)==(b.st_mode&S_IFMT);
}
inline bool sameTime(const timespec& a,const timespec& b) noexcept {
    return a.tv_sec==b.tv_sec && a.tv_nsec==b.tv_nsec;
}
inline bool sameWrittenFile(const struct stat& a,const struct stat& b) noexcept {
    return same(a,b) && a.st_mode==b.st_mode && a.st_size==b.st_size && a.st_nlink==b.st_nlink &&
#if defined(__APPLE__)
           a.st_flags==b.st_flags && sameTime(a.st_mtimespec,b.st_mtimespec) &&
           sameTime(a.st_ctimespec,b.st_ctimespec);
#else
           sameTime(a.st_mtim,b.st_mtim) && sameTime(a.st_ctim,b.st_ctim);
#endif
}
inline bool local(int fd) noexcept {
    struct statfs fs{};
    if (::fstatfs(fd,&fs)!=0) return false;
#if defined(__APPLE__)
    return (fs.f_flags&MNT_LOCAL)!=0 && (fs.f_flags&MNT_RDONLY)==0 &&
           std::strcmp(fs.f_fstypename,"apfs")==0;
#else
    switch (static_cast<unsigned long>(fs.f_type)&0xffffffffUL) {
        case 0xef53UL: case 0x58465342UL: case 0x9123683eUL: // ext, XFS, Btrfs
        case 0x794c7630UL: case 0x01021994UL: // overlayfs CI, tmpfs
            return true;
        default: return false;
    }
#endif
}
inline bool noExternalAcl(int fd) noexcept {
#if defined(__APPLE__)
    errno=0;
    const auto acl=::acl_get_fd_np(fd,ACL_TYPE_EXTENDED);
    if (!acl) return errno==ENOENT; // on an already validated local open fd
    const bool valid=::acl_valid(acl)==0;
    acl_entry_t entry{};
    errno=0;
    // Darwin uses EINVAL for ACL_FIRST_ENTRY when a valid ACL is empty.
    // Any returned entry (including deny entries) or other error fails closed.
    const bool empty=valid && ::acl_get_entry(acl,ACL_FIRST_ENTRY,&entry)==-1 &&
                     errno==EINVAL && entry==nullptr;
    (void)::acl_free(acl);
    return empty;
#else
    (void)fd; // Linux POSIX ACL mask is limited by the zero group mode bits.
    return true;
#endif
}
inline bool privateDirectory(int fd,struct stat& info) noexcept {
    return ::fstat(fd,&info)==0 && S_ISDIR(info.st_mode) && info.st_uid==::geteuid() &&
           (info.st_mode&07777)==0700 && info.st_nlink>0 && local(fd) && noExternalAcl(fd);
}

class Buffer final : public std::streambuf {
public:
    explicit Buffer(int fd) noexcept : fd_(fd) {}
protected:
    std::streamsize xsputn(const char* p,std::streamsize n) override {
        std::streamsize written=0;
        while (written<n) {
            const auto next=::write(fd_,p+written,static_cast<std::size_t>(n-written));
            if (next<0 && errno==EINTR) continue;
            if (next<=0) break;
            written+=next;
        }
        return written;
    }
    int_type overflow(int_type ch=traits_type::eof()) override {
        if (traits_type::eq_int_type(ch,traits_type::eof())) return traits_type::not_eof(ch);
        const char byte=traits_type::to_char_type(ch);
        return xsputn(&byte,1)==1?ch:traits_type::eof();
    }
private:
    int fd_;
};

inline Result renameExclusive(int staging,const char* from,int destination) noexcept {
#if defined(__APPLE__)
    const auto rc=::renameatx_np(staging,from,destination,native::filename,RENAME_EXCL);
#else
    const auto rc=::syscall(SYS_renameat2,staging,from,destination,native::filename,RENAME_NOREPLACE);
#endif
    if (rc==0) return Result::saved;
    const auto err=errno;
    if (err==EEXIST || err==ENOTEMPTY) return Result::exists;
    if (err==ENOSYS || err==ENOTSUP || err==EINVAL) return Result::unsupported;
    return Result::failed;
}

class Pending final {
public:
    static constexpr char wav[]="pending.wav";
    explicit Pending(int parent) noexcept : parent_(parent) {}
    Pending(const Pending&)=delete;
    ~Pending() {
        if (fileCreated_ && dir_) (void)::unlinkat(dir_.get(),wav,0);
        struct stat named{};
        if (stageKnown_ && ::fstatat(parent_,name_.data(),&named,AT_SYMLINK_NOFOLLOW)==0 &&
            same(named,identity_)) (void)::unlinkat(parent_,name_.data(),AT_REMOVEDIR);
    }

    bool make() {
        constexpr char prefix[]=".voxgleam-native-pending-";
        constexpr char hex[]="0123456789abcdef";
        std::memcpy(name_.data(),prefix,sizeof(prefix)-1);
        std::random_device random;
        for (auto attempt=0;attempt<6;++attempt) {
            for (auto index=std::size_t{sizeof(prefix)-1};index+1<name_.size();) {
                const auto r=static_cast<std::uint32_t>(random());
                for (auto shift=0u;shift<32 && index+1<name_.size();shift+=4)
                    name_[index++]=hex[(r>>shift)&15];
            }
            if (::mkdirat(parent_,name_.data(),0700)==0) {
                if (::fstatat(parent_,name_.data(),&identity_,AT_SYMLINK_NOFOLLOW)!=0 ||
                    !S_ISDIR(identity_.st_mode) || identity_.st_uid!=::geteuid()) return false;
                stageKnown_=true;
                dir_.reset(::openat(parent_,name_.data(),O_RDONLY|O_CLOEXEC|O_DIRECTORY|O_NOFOLLOW));
                return intact();
            }
            if (errno!=EEXIST) return false;
        }
        return false;
    }
    [[nodiscard]] bool intact() const noexcept {
        struct stat held{},named{};
        return dir_ && privateDirectory(dir_.get(),held) && same(held,identity_) &&
               ::fstatat(parent_,name_.data(),&named,AT_SYMLINK_NOFOLLOW)==0 && same(held,named);
    }
    [[nodiscard]] Fd openFile() noexcept {
        Fd file(::openat(dir_.get(),wav,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600));
        fileCreated_=static_cast<bool>(file);
        return file;
    }
    [[nodiscard]] int fd() const noexcept { return dir_.get(); }
    void moved() noexcept { fileCreated_=false; }
private:
    int parent_;
    Fd dir_;
    std::array<char,61> name_{};
    struct stat identity_{};
    bool stageKnown_{},fileCreated_{};
};

inline bool packedFile(int fd,struct stat& info,native::Format format) noexcept {
    const auto count=format.frames*3;
    return ::fstat(fd,&info)==0 && S_ISREG(info.st_mode) && info.st_uid==::geteuid() &&
           info.st_nlink==1 && (info.st_mode&07777)==0600 && info.st_size>=0 &&
           static_cast<std::uint64_t>(info.st_size)==44+count+(count&1) && noExternalAcl(fd);
}
#else
inline constexpr bool supported=false;
#endif
} // namespace detail

[[nodiscard]] constexpr bool platformSupported() noexcept { return detail::supported; }

// Single off-realtime owner: absence of a new explicit chooser result, lack
// of permission, a superseding choice, or teardown must invalidate this
// ticket. The selected directory is its held object even if its display path
// moves. Never resolve destination strings, use a default, or replace a file.
// On Darwin this uses a named source in a private local directory. The
// prototype does not defend against arbitrary same-UID writers with access to
// that directory. Do not opt in from a host without that isolation guarantee.
class DirectoryLease final {
public:
    DirectoryLease(DirectoryLease&& other) noexcept
#if defined(__APPLE__) || (defined(__linux__) && defined(SYS_renameat2))
        : directory_(std::move(other.directory_)),identity_(other.identity_),
          revision_(std::exchange(other.revision_,0)) {
        if (other.busy_) revision_=0; // a reentrant move cannot transfer a grant in use
    }
#else
        : revision_(std::exchange(other.revision_,0)) {}
#endif
    DirectoryLease(const DirectoryLease&)=delete;
    DirectoryLease& operator=(const DirectoryLease&)=delete;

    [[nodiscard]] static std::optional<DirectoryLease> pin(
            ChooserReview review,OptIn optIn=OptIn::disabled) noexcept {
#if defined(__APPLE__) || (defined(__linux__) && defined(SYS_renameat2))
        if (optIn!=OptIn::trustedPrivateDirectory || !review.explicitlyChosen ||
            !review.revision || review.directory<0) return {};
        detail::Fd held(::fcntl(review.directory,F_DUPFD_CLOEXEC,3));
        struct stat identity{};
        if (!held || !detail::privateDirectory(held.get(),identity)) return {};
        return DirectoryLease(std::move(held),identity,review.revision);
#else
        (void)review; (void)optIn;
        return {};
#endif
    }

    void revoke() noexcept { revision_=0; }

    // fresh() is serialized with the same real capture/chooser owner, not a
    // previously cached array of booleans. It must recheck existing permission,
    // the exact input and the exact chooser generation for this completed take.
    template <typename Current>
    [[nodiscard]] Result publish(native::ClosedTake& take,Current&& fresh) noexcept {
#if defined(__APPLE__) || (defined(__linux__) && defined(SYS_renameat2))
        if (!revision_ || busy_) return Result::stale;
        const auto revision=revision_;
        busy_=true;
        struct Unbusy { bool& flag; ~Unbusy() { flag=false; } } unbusy{busy_};
        detail::Fd operation(::fcntl(directory_.get(),F_DUPFD_CLOEXEC,3));
        const auto directoryStillPrivate=[&] {
            struct stat current{};
            return operation && detail::privateDirectory(operation.get(),current) && detail::same(identity_,current);
        };
        native::Id authorizedTake{};
        try {
            if (!directoryStillPrivate()) { revoke(); return Result::unsafe; }
            const auto before=fresh();
            if (!revision_ || before.destinationRevision!=revision || !take.canPublish(before))
                return Result::stale;
            authorizedTake=before.lease;
            struct stat exists{};
            if (::fstatat(operation.get(),native::filename,&exists,AT_SYMLINK_NOFOLLOW)==0)
                return Result::exists;
            if (errno!=ENOENT) return Result::unsafe;
            detail::Pending staging(operation.get());
            if (!staging.make()) return Result::unsafe;
            auto writable=staging.openFile();
            struct stat empty{};
            if (!writable || ::fstat(writable.get(),&empty)!=0 || !S_ISREG(empty.st_mode) ||
                empty.st_nlink!=1 || empty.st_size!=0 || empty.st_uid!=::geteuid() ||
                (empty.st_mode&07777)!=0600 || !detail::noExternalAcl(writable.get()))
                return Result::unsafe;
            detail::Buffer buffer(writable.get());
            std::ostream stream(&buffer);
            if (!take.writeWav(stream,before)) return Result::failed;
            int synced;
            do { synced=::fsync(writable.get()); } while (synced<0 && errno==EINTR);
            if (synced!=0) return Result::failed;
            struct stat expected{};
            if (!detail::packedFile(writable.get(),expected,take.format()) || !detail::same(empty,expected))
                return Result::unsafe;
            detail::Fd proof(::fcntl(writable.get(),F_DUPFD_CLOEXEC,3));
            if (!proof || !writable.close()) return Result::failed;

            const auto after=fresh();
            if (revision_!=revision || after.lease!=before.lease || after.destinationRevision!=revision) {
                take.revoke(before.lease);
                return Result::stale;
            }
            if (!take.canPublish(after)) return Result::stale;
            struct stat stillOpen{},stillNamed{};
            if (!directoryStillPrivate() || !staging.intact() ||
                !detail::packedFile(proof.get(),stillOpen,take.format()) ||
                ::fstatat(staging.fd(),detail::Pending::wav,&stillNamed,AT_SYMLINK_NOFOLLOW)!=0 ||
                !detail::sameWrittenFile(expected,stillOpen) || !detail::sameWrittenFile(stillOpen,stillNamed)) {
                revoke();
                take.revoke(before.lease);
                return Result::unsafe;
            }
            const auto result=detail::renameExclusive(staging.fd(),detail::Pending::wav,operation.get());
            if (result==Result::saved) {
                staging.moved();
                revoke();
                take.revoke(before.lease);
            }
            return result; // No directory-durability promise or post-commit delete.
        } catch (...) {
            revoke();
            if (authorizedTake) take.revoke(authorizedTake);
            return Result::failed;
        }
#else
        (void)take; (void)fresh;
        return Result::unsupported;
#endif
    }

private:
#if defined(__APPLE__) || (defined(__linux__) && defined(SYS_renameat2))
    DirectoryLease(detail::Fd held,const struct stat& identity,native::Id revision) noexcept
        : directory_(std::move(held)),identity_(identity),revision_(revision) {}
    detail::Fd directory_;
    struct stat identity_{};
    bool busy_{};
#endif
    native::Id revision_{};
};
} // namespace voxgleam::recording::native_capture_destination
