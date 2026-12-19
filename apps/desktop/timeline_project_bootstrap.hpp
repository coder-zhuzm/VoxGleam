// SPDX-License-Identifier: MIT
// Explicit bootstrap of one independently app-private linked-edit workspace.
#pragma once
#include "core/recording/native_paired_take_catalog.hpp"
#include <stop_token>
#include <memory>

#if (defined(__linux__) && defined(SYS_renameat2) && defined(O_PATH)) || \
    (defined(__APPLE__) && defined(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES) && \
     defined(IOPOL_MATERIALIZE_DATALESS_FILES_OFF) && defined(SF_DATALESS) && defined(O_NOFOLLOW_ANY))
#if defined(__linux__)
#include <sys/random.h>
#endif

namespace voxgleam::desktop::timeline_project_bootstrap {
namespace nc=recording::native_paired_take_catalog;
namespace r=nc::catalog::r;
namespace fd=nc::fd;
enum class Action { createNew, openExisting };
enum class Status { ready, exists, missing, unsupported, unsafe, io, syncUnconfirmed, cancelled, createdDuringCancellation };
struct Project {
    r::Key key{};
    std::shared_ptr<const nc::Store> catalog;
};
struct Result {Status status{Status::io};std::optional<Project> project;};
namespace detail {
inline constexpr char groupLeaf[]="workspace-v1";
inline constexpr char keyLeaf[]="project.key";
inline constexpr char catalogLeaf[]="paired-catalog";
inline constexpr std::array<std::uint8_t,12> magic{'V','G','E','D','I','T','I','D',1,0,0,0};
inline constexpr std::size_t authenticated=magic.size()+16, bytes=authenticated+32;
using KeyBlob=std::array<std::uint8_t,bytes>;
constexpr int dirFlags=O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW;

[[nodiscard]] inline std::optional<r::Key> randomKey() noexcept {
    r::Key out{};
#if defined(__APPLE__)
    ::arc4random_buf(out.data(),out.size());
#else
    std::size_t at=0;
    while(at<out.size()) {
        const auto got=::getrandom(out.data()+at,out.size()-at,0);
        if(got<0 && errno==EINTR)continue;
        if(got<=0)return {};
        at+=static_cast<std::size_t>(got);
    }
#endif
    return r::detail::nonzero(out)?std::optional{out}:std::nullopt;
}
[[nodiscard]] inline std::optional<KeyBlob> encode(const r::Key& key) {
    if(!r::detail::nonzero(key))return {};
    KeyBlob out{};
    std::copy(magic.begin(),magic.end(),out.begin());
    std::copy(key.begin(),key.end(),out.begin()+magic.size());
    const auto hash=r::detail::checksum(std::span<const std::uint8_t>(out).first(authenticated));
    if(!hash)return {};
    std::copy(hash->begin(),hash->end(),out.begin()+authenticated);return out;
}
[[nodiscard]] inline std::optional<r::Key> decode(const KeyBlob& in) {
    if(!std::equal(magic.begin(),magic.end(),in.begin()))return {};
    const auto hash=r::detail::checksum(std::span<const std::uint8_t>(in).first(authenticated));
    if(!hash || !std::equal(hash->begin(),hash->end(),in.begin()+authenticated))return {};
    r::Key key{};std::copy_n(in.begin()+magic.size(),key.size(),key.begin());
    return r::detail::nonzero(key)?std::optional{key}:std::nullopt;
}
[[nodiscard]] inline bool heldName(int parent,const char* name,const struct stat& opened) noexcept {
    struct stat entry{};
    return ::fstatat(parent,name,&entry,AT_SYMLINK_NOFOLLOW)==0 && fd::same(opened,entry);
}
[[nodiscard]] inline fd::Fd openPrivateChild(int parent,const char* name,dev_t device,struct stat& proven) noexcept {
    fd::Fd child(::openat(parent,name,dirFlags));
    if(!child || !fd::privateDirectory(child.get(),proven) || proven.st_dev!=device ||
       !heldName(parent,name,proven))return fd::Fd{};
    return child;
}
[[nodiscard]] inline std::optional<r::Key> readKey(int directory,dev_t device) {
    struct stat before{},opened{},after{};
    if(::fstatat(directory,keyLeaf,&before,AT_SYMLINK_NOFOLLOW)!=0 ||
       !nc::detail::rawEntry(before,device,bytes))return {};
#if defined(__linux__)
    const fd::Fd metadata(::openat(directory,keyLeaf,O_PATH|O_NOFOLLOW|O_CLOEXEC));
    struct stat m{};
    if(!metadata || !fd::local(metadata.get()) || ::fstat(metadata.get(),&m)!=0 ||
       !fd::sameWrittenFile(m,before))return {};
#endif
    const fd::Fd file(::openat(directory,keyLeaf,nc::detail::openFlags));
    const auto flags=file?::fcntl(file.get(),F_GETFL):-1;
    if(flags<0 || (flags&O_ACCMODE)!=O_RDONLY || !nc::detail::observed(file.get(),opened,device,bytes) ||
       !fd::sameWrittenFile(opened,before))return {};
    KeyBlob blob{};
    if(!nc::detail::readExact(file.get(),blob) || !nc::detail::observed(file.get(),after,device,bytes) ||
       !fd::sameWrittenFile(opened,after) || !nc::detail::exactName(directory,keyLeaf,after))return {};
    return decode(blob);
}

class Stage final {
public:
    Stage(int root,dev_t volume):root_(root),volume_(volume){}
    Stage(const Stage&)=delete;
    ~Stage() {
        if(!owns_ || committed_ || !heldName(root_,leaf_.c_str(),identity_))return;
        if(catalogMade_ && heldName(group_.get(),catalogLeaf,catalogIdentity_)) (void)::unlinkat(group_.get(),catalogLeaf,AT_REMOVEDIR);
        if(keyMade_ && heldName(group_.get(),keyLeaf,keyIdentity_)) (void)::unlinkat(group_.get(),keyLeaf,0);
        (void)::unlinkat(root_,leaf_.c_str(),AT_REMOVEDIR);
    }
    [[nodiscard]] bool create(const r::Key& key) {
        constexpr char hex[]="0123456789abcdef";
        for(unsigned tryNo=0;tryNo<8;++tryNo){
            const auto nonce=randomKey();if(!nonce)return false;
            leaf_=".pending-";
            for(const auto b:*nonce){leaf_+=hex[b>>4];leaf_+=hex[b&15];}
            if(::mkdirat(root_,leaf_.c_str(),0700)==0)break;
            if(errno!=EEXIST || tryNo==7)return false;
        }
        if(::fstatat(root_,leaf_.c_str(),&identity_,AT_SYMLINK_NOFOLLOW)!=0 || !S_ISDIR(identity_.st_mode) ||
           identity_.st_uid!=::geteuid() || identity_.st_dev!=volume_)return false;
        owns_=true;
        struct stat opened{};
        auto pinned=openPrivateChild(root_,leaf_.c_str(),volume_,opened);
        if(!pinned || !fd::same(identity_,opened))return false;
        group_.reset(::fcntl(pinned.get(),F_DUPFD_CLOEXEC,3));
        if(!group_)return false;
        if(::mkdirat(group_.get(),catalogLeaf,0700)!=0 ||
           ::fstatat(group_.get(),catalogLeaf,&catalogIdentity_,AT_SYMLINK_NOFOLLOW)!=0 ||
           !S_ISDIR(catalogIdentity_.st_mode) || catalogIdentity_.st_uid!=::geteuid())return false;
        catalogMade_=true;
        const fd::Fd newDir=openPrivateChild(group_.get(),catalogLeaf,volume_,opened);
        if(!newDir || !fd::same(catalogIdentity_,opened) || !nc::detail::sync(newDir.get()))return false;
        const auto bytesOut=encode(key);if(!bytesOut)return false;
        fd::Fd keyFile(::openat(group_.get(),keyLeaf,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC|O_NOFOLLOW,0600));
        if(!keyFile || ::fstat(keyFile.get(),&keyIdentity_)!=0 || !S_ISREG(keyIdentity_.st_mode) ||
           keyIdentity_.st_uid!=::geteuid())return false;
        keyMade_=true;
        if(!nc::detail::writeAll(keyFile.get(),*bytesOut) || !nc::detail::sync(keyFile.get()) ||
           !keyFile.close() || readKey(group_.get(),volume_)!=key || !nc::detail::sync(group_.get()))return false;
        return heldName(root_,leaf_.c_str(),identity_) && heldName(group_.get(),catalogLeaf,catalogIdentity_) &&
               heldName(group_.get(),keyLeaf,keyIdentity_);
    }
    [[nodiscard]] Status publish() noexcept {
        if(!owns_ || !heldName(root_,leaf_.c_str(),identity_))return Status::unsafe;
#if defined(__APPLE__)
        const auto rc=::renameatx_np(root_,leaf_.c_str(),root_,groupLeaf,RENAME_EXCL);
#else
        const auto rc=::syscall(SYS_renameat2,root_,leaf_.c_str(),root_,groupLeaf,RENAME_NOREPLACE);
#endif
        if(rc!=0) {
            if(errno==EEXIST || errno==ENOTEMPTY)return Status::exists;
            if(errno==ENOSYS || errno==EINVAL || errno==ENOTSUP)return Status::unsupported;
            return Status::io;
        }
        committed_=true; // never undo a visible workspace
        return nc::detail::sync(root_) && heldName(root_,groupLeaf,identity_)?Status::ready:Status::syncUnconfirmed;
    }
private:
    int root_;
    dev_t volume_;
    fd::Fd group_;
    std::string leaf_;
    struct stat identity_{},keyIdentity_{},catalogIdentity_{};
    bool owns_{},catalogMade_{},keyMade_{},committed_{};
};
} // namespace detail

// Intent is an explicit "create" or "open". root capability MUST have
// been independently provisioned in the app's own storage; callers must not
// borrow a chooser result, a recording folder, or a path from .vgedits.
// Off UI/audio; no directory discovery, old formats, or recovery fallback.
[[nodiscard]] inline Result runAct(int authorizedAppRoot,Action action,std::stop_token stop={}) noexcept try {
    if(stop.stop_requested())return {Status::cancelled,{}};
    if(action!=Action::createNew && action!=Action::openExisting)return {Status::unsafe,{}};
#if defined(__APPLE__)
    const voxgleam::app::suggestion_file::detail::NoMaterialize local;
    if(!local.ready)return {Status::unsupported,{}};
#endif
    const fd::Fd root(::fcntl(authorizedAppRoot,F_DUPFD_CLOEXEC,3));
    struct stat rootId{};
    if(!root || !fd::privateDirectory(root.get(),rootId))return {Status::unsafe,{}};
#if defined(__linux__)
    const auto flags=::fcntl(root.get(),F_GETFL);
    if(flags<0 || (flags&O_PATH))return {Status::unsafe,{}};
#endif
    using namespace detail;
    struct stat present{};
    const auto current=::fstatat(root.get(),groupLeaf,&present,AT_SYMLINK_NOFOLLOW);
    if(current!=0 && errno!=ENOENT)return {Status::unsafe,{}};
    std::optional<r::Key> expected;
    if(action==Action::createNew) {
        if(current==0)return {Status::exists,{}};
        expected=randomKey();if(!expected)return {Status::io,{}};
        Stage stage(root.get(),rootId.st_dev);
        if(!stage.create(*expected))return {Status::io,{}};
        if(stop.stop_requested())return {Status::cancelled,{}};
        const auto published=stage.publish();if(published!=Status::ready)return {published,{}};
    } else if(current!=0)return {Status::missing,{}};

    struct stat ws{},dir{},stillRoot{};
    const auto group=openPrivateChild(root.get(),groupLeaf,rootId.st_dev,ws);
    if(!group || (action==Action::openExisting && !fd::same(ws,present)))
        return {expected?Status::syncUnconfirmed:Status::unsafe,{}};
    const auto child=openPrivateChild(group.get(),catalogLeaf,rootId.st_dev,dir);
    const auto key=readKey(group.get(),rootId.st_dev);
    if(!child || !key || (expected && *expected!=*key))
        return {expected?Status::syncUnconfirmed:Status::unsafe,{}};
    auto catalog=nc::Store::pinAppPrivateDirectory(child.get());
    if(!catalog || !nc::detail::sync(child.get()) || !nc::detail::sync(group.get()) || !nc::detail::sync(root.get()) ||
       !heldName(root.get(),groupLeaf,ws) || !heldName(group.get(),catalogLeaf,dir) ||
       !fd::privateDirectory(root.get(),stillRoot) || !fd::same(stillRoot,rootId))
        return {Status::syncUnconfirmed,{}};
    if(stop.stop_requested())
        return {expected?Status::createdDuringCancellation:Status::cancelled,{}};
    return {Status::ready,Project{*key,std::make_shared<const nc::Store>(std::move(*catalog))}};
} catch(...) {return {Status::io,{}};}
} // namespace voxgleam::desktop::timeline_project_bootstrap
#endif
