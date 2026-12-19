// SPDX-License-Identifier: MIT
#pragma once
#include "core/recording/paired_take_catalog.hpp"
#include "core/recording/native_capture_destination.hpp"
#if defined(__APPLE__)
#include "core/use_case/suggestion_file.hpp"
#endif

namespace voxgleam::recording::native_paired_take_catalog {
namespace catalog=paired_take_catalog;
#if (defined(__linux__) && defined(SYS_renameat2) && defined(O_PATH)) || \
    (defined(__APPLE__) && defined(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES) && \
     defined(IOPOL_MATERIALIZE_DATALESS_FILES_OFF) && defined(SF_DATALESS) && defined(O_NOFOLLOW_ANY))
inline constexpr bool supported=true;
namespace fd=native_capture_destination::detail;
namespace detail {

using Name=std::array<char,70>; // 64 key chars, ".vgr" and NUL; no user path
[[nodiscard]] inline std::optional<Name> named(catalog::Address address) noexcept {
    if(!catalog::r::detail::nonzero(address.project) || !catalog::r::detail::nonzero(address.take)) return {};
    constexpr char hex[]="0123456789abcdef";
    Name out{};
    std::size_t at{};
    for(const auto& key:{address.project,address.take})
        for(auto x:key) {out[at++]=hex[x>>4];out[at++]=hex[x&15];}
    std::copy_n(".vgr",4,out.data()+at);
    return out;
}
[[nodiscard]] inline bool rawEntry(const struct stat& s,dev_t device,std::size_t bytes) noexcept {
    return S_ISREG(s.st_mode) && s.st_dev==device && s.st_uid==::geteuid() &&
           s.st_nlink==1 && (s.st_mode&07777)==0600 &&
           s.st_size>=0 && static_cast<std::uint64_t>(s.st_size)==bytes
#if defined(__APPLE__)
           && !(s.st_flags&SF_DATALESS)
#endif
           ;
}
[[nodiscard]] inline bool observed(int file,struct stat& s,dev_t device,std::size_t bytes) noexcept {
    return ::fstat(file,&s)==0 && rawEntry(s,device,bytes) && fd::local(file) && fd::noExternalAcl(file);
}
[[nodiscard]] inline bool exactName(int parent,const char* leaf,const struct stat& expected) noexcept {
    struct stat current{};
    return ::fstatat(parent,leaf,&current,AT_SYMLINK_NOFOLLOW)==0 && fd::sameWrittenFile(current,expected);
}
[[nodiscard]] inline bool sync(int file) noexcept {
    int rc;
    do {rc=::fsync(file);} while(rc<0 && errno==EINTR);
    return rc==0;
}
[[nodiscard]] inline bool writeAll(int d,std::span<const std::uint8_t> bytes) noexcept {
    while(!bytes.empty()) {
        const auto k=::write(d,bytes.data(),bytes.size());
        if(k<0 && errno==EINTR) continue;
        if(k<=0) return false;
        bytes=bytes.subspan(static_cast<std::size_t>(k));
    }
    return true;
}
[[nodiscard]] inline bool readExact(int d,std::span<std::uint8_t> bytes) noexcept {
    std::size_t at{};
    while(at<bytes.size()) {
        const auto k=::pread(d,bytes.data()+at,bytes.size()-at,static_cast<off_t>(at));
        if(k<0 && errno==EINTR) continue;
        if(k<=0) return false;
        at+=static_cast<std::size_t>(k);
    }
    std::uint8_t extra{};
    ssize_t k;
    do {k=::pread(d,&extra,1,static_cast<off_t>(at));} while(k<0 && errno==EINTR);
    return k==0;
}

// Darwin rejects combining O_NOFOLLOW with O_NOFOLLOW_ANY (EINVAL).
// Keep the stricter all-components guard there, with no permissive fallback.
constexpr auto openFlags=O_RDONLY|O_CLOEXEC|O_NONBLOCK|O_NOCTTY
#if defined(__APPLE__)
    |O_NOFOLLOW_ANY
#else
    |O_NOFOLLOW
#endif
    ;
class Pending final {
public:
    explicit Pending(int parent) noexcept : parent_(parent) {}
    Pending(const Pending&)=delete;
    ~Pending() {
        struct stat found{};
        if(owned_ && ::fstatat(parent_,leaf_.data(),&found,AT_SYMLINK_NOFOLLOW)==0 &&
           fd::same(created_,found)) (void)::unlinkat(parent_,leaf_.data(),0);
    }
    [[nodiscard]] fd::Fd create(dev_t device) {
        constexpr char prefix[]=".vg-catalog-pending-";
        constexpr char hex[]="0123456789abcdef";
        std::copy_n(prefix,sizeof(prefix)-1,leaf_.data());
        std::random_device rng;
        for(unsigned trial=0;trial<8;++trial) {
            auto at=sizeof(prefix)-1;
            for(unsigned word=0;word<4;++word) {
                const auto x=static_cast<std::uint32_t>(rng());
                for(unsigned shift=0;shift<32;shift+=4) leaf_[at++]=hex[(x>>shift)&15u];
            }
            fd::Fd out(::openat(parent_,leaf_.data(),
              O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK,0600));
            if(out) {
                owned_=::fstat(out.get(),&created_)==0 && S_ISREG(created_.st_mode) && created_.st_dev==device &&
                    created_.st_uid==::geteuid();
                if(!owned_) return fd::Fd{};
                struct stat empty{};
                if(!observed(out.get(),empty,device,0) || !fd::same(created_,empty) ||
                   !exactName(parent_,leaf_.data(),empty)) return fd::Fd{};
                return out;
            }
            if(errno!=EEXIST) return fd::Fd{};
        }
        return fd::Fd{};
    }
    [[nodiscard]] bool ours(const struct stat& s) const noexcept {return owned_ && fd::same(s,created_);}
    [[nodiscard]] const char* name() const noexcept {return leaf_.data();}
    void committed() noexcept {owned_=false;}
private:
    int parent_;
    std::array<char,sizeof(".vg-catalog-pending-")+32> leaf_{};
    struct stat created_{};
    bool owned_{};
};
} // namespace detail

// Adopt only the independent, already-authorized application-private
// catalog directory descriptor. This class does not inspect a path, trust
// a chooser-selected audio folder, create directories or mint authority.
// The owner provisions and scopes that catalog before giving us this FD.
// All calls run off the audio/UI thread; arbitrary same-UID mutation of
// trusted app storage is outside the protection model.
class Store final {
public:
    Store(Store&&)=default;
    Store(const Store&)=delete;
    Store& operator=(const Store&)=delete;
    [[nodiscard]] static std::optional<Store> pinAppPrivateDirectory(int authorized) noexcept {
        fd::Fd root(::fcntl(authorized,F_DUPFD_CLOEXEC,3));
        struct stat s{};
        if(!root || !fd::privateDirectory(root.get(),s)) return {};
        const auto flags=::fcntl(root.get(),F_GETFL);
        if(flags<0
#if defined(__linux__)
           || (flags&O_PATH)
#endif
        ) return {};
        return Store(std::move(root),s);
    }

    [[nodiscard]] catalog::Write insertNew(catalog::Address address,const catalog::Encoded& bytes) const noexcept try {
        using W=catalog::Write;
        const auto name=detail::named(address);
        const auto row=catalog::detail::decode(bytes);
        if(!name || !row || catalog::Address{row->sealed.project,row->sealed.take}!=address) return W::invalid;
        if(!current()) return W::failed;
#if defined(__APPLE__)
        const voxgleam::app::suggestion_file::detail::NoMaterialize safe;
        if(!safe.ready) return W::unsupported;
#endif
        struct stat already{};
        if(::fstatat(root_.get(),name->data(),&already,AT_SYMLINK_NOFOLLOW)==0) return W::collision;
        if(errno!=ENOENT) return W::failed;
        detail::Pending stage(root_.get());
        auto out=stage.create(identity_.st_dev);
        if(!out || !detail::writeAll(out.get(),bytes) || !detail::sync(out.get())) return W::failed;
        struct stat written{},readBack{};
        if(!detail::observed(out.get(),written,identity_.st_dev,catalog::rowBytes) ||
           !stage.ours(written) || !detail::exactName(root_.get(),stage.name(),written)) return W::failed;
        fd::Fd proof(::openat(root_.get(),stage.name(),detail::openFlags));
        if(!proof || !detail::observed(proof.get(),readBack,identity_.st_dev,catalog::rowBytes) ||
           !fd::sameWrittenFile(written,readBack) || !out.close()) return W::failed;
        catalog::Encoded verified{};
        if(!detail::readExact(proof.get(),verified) || verified!=bytes || !current() ||
           !detail::observed(proof.get(),readBack,identity_.st_dev,catalog::rowBytes) ||
           !fd::sameWrittenFile(written,readBack) || !detail::exactName(root_.get(),stage.name(),readBack))
            return W::failed;
#if defined(__APPLE__)
        const auto result=::renameatx_np(root_.get(),stage.name(),root_.get(),name->data(),RENAME_EXCL);
#else
        const auto result=::syscall(SYS_renameat2,root_.get(),stage.name(),root_.get(),name->data(),RENAME_NOREPLACE);
#endif
        if(result!=0) {
            const auto why=errno;
            if(why==EEXIST || why==ENOTEMPTY) return W::collision;
            if(why==ENOTSUP || why==ENOSYS || why==EINVAL) return W::unsupported;
            return W::failed;
        }
        stage.committed(); // final leaf is never deleted or reopened writable
        // Rename may update ctime. Prove unchanged original content via
        // descriptor read-back and exact post-rename name identity instead.
        if(!detail::sync(root_.get()) || !current() ||
           !detail::observed(proof.get(),readBack,identity_.st_dev,catalog::rowBytes) || !fd::same(written,readBack) ||
           !detail::exactName(root_.get(),name->data(),readBack) ||
           !detail::readExact(proof.get(),verified) || verified!=bytes ||
           !detail::exactName(root_.get(),name->data(),readBack)) return W::syncUnconfirmed;
        return W::stored;
    } catch(...) {return catalog::Write::failed;}

    // Exact read-only descriptor, bounded data, no enumeration. Flush directory
    // metadata before offering the row: a visible prior exclusive rename with
    // failed directory sync is not sufficient. This never changes file bytes
    // or introduces another name; if directory sync is unsupported, fail
    // closed instead of promising durably registered media.
    [[nodiscard]] std::optional<catalog::Encoded> find(catalog::Address address) const noexcept try {
        const auto name=detail::named(address);
        if(!name || !current()) return {};
#if defined(__APPLE__)
        const voxgleam::app::suggestion_file::detail::NoMaterialize safe;
        if(!safe.ready) return {};
#endif
        struct stat before{},opened{},after{};
        if(::fstatat(root_.get(),name->data(),&before,AT_SYMLINK_NOFOLLOW)!=0 ||
           !detail::rawEntry(before,identity_.st_dev,catalog::rowBytes)) return {};
#if defined(__linux__)
        const fd::Fd metadata(::openat(root_.get(),name->data(),O_PATH|O_NOFOLLOW|O_CLOEXEC));
        struct stat pinned{};
        if(!metadata || !fd::local(metadata.get()) || ::fstat(metadata.get(),&pinned)!=0 ||
           !fd::sameWrittenFile(before,pinned)) return {};
#endif
        const fd::Fd file(::openat(root_.get(),name->data(),detail::openFlags));
        if(!file || !detail::observed(file.get(),opened,identity_.st_dev,catalog::rowBytes) ||
           !fd::sameWrittenFile(before,opened)) return {};
        catalog::Encoded bytes{};
        if(!detail::readExact(file.get(),bytes)) return {};
        const auto row=catalog::detail::decode(bytes);
        if(!row || catalog::Address{row->sealed.project,row->sealed.take}!=address ||
           !detail::sync(root_.get()) || !current() ||
           !detail::observed(file.get(),after,identity_.st_dev,catalog::rowBytes) ||
           !fd::sameWrittenFile(before,after) || !detail::exactName(root_.get(),name->data(),after)) return {};
        return bytes;
    } catch(...) {return {};}
private:
    Store(fd::Fd pinned,const struct stat& observed) noexcept : root_(std::move(pinned)),identity_(observed) {}
    [[nodiscard]] bool current() const noexcept {
        struct stat found{};
        return root_ && fd::privateDirectory(root_.get(),found) && fd::same(identity_,found);
    }
    fd::Fd root_;
    struct stat identity_;
};
#else
inline constexpr bool supported=false;
#endif
} // namespace voxgleam::recording::native_paired_take_catalog
