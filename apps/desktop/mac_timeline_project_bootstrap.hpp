// SPDX-License-Identifier: MIT
// Optional app-private composition point for the Mac Workbench command.
#pragma once
#if defined(__APPLE__) && \
    ((defined(VOXGLEAM_ENABLE_MAC_TIMELINE_PROJECT_PILOT) && VOXGLEAM_ENABLE_MAC_TIMELINE_PROJECT_PILOT) || \
     (defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION))
#if defined(VOXGLEAM_ENABLE_MAC_TIMELINE_PROJECT_PILOT) && VOXGLEAM_ENABLE_MAC_TIMELINE_PROJECT_PILOT
#include "apps/desktop/mac_timeline_project_controller.hpp"
#endif
#include "apps/desktop/timeline_project_bootstrap.hpp"
#include "apps/desktop/timeline_project_executor.hpp"
#include <pwd.h>

namespace voxgleam::desktop::mac_timeline_project_bootstrap {
namespace base=timeline_project_bootstrap;
namespace fd=base::fd;
namespace local=voxgleam::app::suggestion_file::detail;
using Worker=timeline_project_executor::Serial;

namespace detail {
inline constexpr char appLeaf[]="VoxGleam Timeline Preview";
[[nodiscard]] inline bool noGrant(int fd) noexcept {
    errno=0;
    auto acl=::acl_get_fd_np(fd,ACL_TYPE_EXTENDED);
    if(!acl)return errno==ENOENT;
    bool ok=::acl_valid(acl)==0;
    auto which=ACL_FIRST_ENTRY;
    while(ok) {
        acl_entry_t entry{};
        errno=0;
        if(::acl_get_entry(acl,which,&entry)!=0) {ok=errno==EINVAL;break;}
        acl_tag_t type{};
        if(::acl_get_tag_type(entry,&type)!=0 || type!=ACL_EXTENDED_DENY) {ok=false;break;}
        which=ACL_NEXT_ENTRY;
    }
    (void)::acl_free(acl);return ok;
}
[[nodiscard]] inline bool safeDirectory(int d,uid_t uid,bool needsUser) noexcept {
    struct stat s{};struct statfs v{};
    return ::fstat(d,&s)==0 && S_ISDIR(s.st_mode) &&
           (s.st_uid==uid || (!needsUser && s.st_uid==0)) && !(s.st_mode&0022) &&
           ::fstatfs(d,&v)==0 && (v.f_flags&MNT_LOCAL) && noGrant(d);
}
[[nodiscard]] inline fd::Fd child(int d,const char* name,uid_t uid,bool owner) noexcept {
    fd::Fd out(::openat(d,name,base::detail::dirFlags));
    return out && safeDirectory(out.get(),uid,owner)?std::move(out):fd::Fd{};
}
[[nodiscard]] inline fd::Fd support() {
    struct passwd record{};struct passwd* found=nullptr;
    std::array<char,16384> scratch{};
    const auto uid=::geteuid();
    if(!uid || ::getuid()!=uid || ::getpwuid_r(uid,&record,scratch.data(),scratch.size(),&found)!=0 ||
       !found || record.pw_uid!=uid || !record.pw_dir)return fd::Fd{};
    const std::filesystem::path home(record.pw_dir);
    if(!home.is_absolute() || home==home.root_path() || home!=home.lexically_normal() ||
       !local::localMountTable(home.native()))return fd::Fd{};
    fd::Fd d(::open("/",base::detail::dirFlags));
    if(!d || !safeDirectory(d.get(),uid,false))return fd::Fd{};
    for(const auto& segment:home.relative_path()) {
        if(segment.empty() || segment=="." || segment=="..")return fd::Fd{};
        const auto next=child(d.get(),segment.c_str(),uid,false);
        if(!next)return fd::Fd{};
        d.reset(::fcntl(next.get(),F_DUPFD_CLOEXEC,3));
        if(!d)return fd::Fd{};
    }
    if(!safeDirectory(d.get(),uid,true))return fd::Fd{};
    const auto library=child(d.get(),"Library",uid,true);
    return library?child(library.get(),"Application Support",uid,true):fd::Fd{};
}
} // namespace detail

// Call only inside the app worker after the explicit Workbench command.
// Open never mkdirs. Create may make just the fixed app-owned pilot root
// and its exclusive workspace transaction, never arbitrary user paths.
[[nodiscard]] inline base::Result run(base::Action action,std::stop_token stop={}) noexcept try {
    using S=base::Status;
#if !defined(VOXGLEAM_ENABLE_MAC_TIMELINE_PROJECT_PILOT) || !VOXGLEAM_ENABLE_MAC_TIMELINE_PROJECT_PILOT
    // The recorder can only adopt the independently created workspace.
    // Even an accidental create call is refused before account lookup.
    if(action!=base::Action::openExisting)return {S::unsupported,{}};
#endif
    if(stop.stop_requested())return {S::cancelled,{}};
    const local::NoMaterialize noHydration;
    if(!noHydration.ready)return {S::unsupported,{}};
    auto parent=detail::support();
    if(!parent)return {S::unsafe,{}};
    if(action!=base::Action::createNew && action!=base::Action::openExisting)return {S::unsafe,{}};
    if(action==base::Action::createNew) {
        if(stop.stop_requested())return {S::cancelled,{}};
        if(::mkdirat(parent.get(),detail::appLeaf,0700)!=0 && errno!=EEXIST)return {S::io,{}};
        if(!base::nc::detail::sync(parent.get()))return {S::syncUnconfirmed,{}};
    }
    fd::Fd directory(::openat(parent.get(),detail::appLeaf,base::detail::dirFlags));
    if(!directory)return {errno==ENOENT?S::missing:S::unsafe,{}};
    struct stat concrete{};
    if(!fd::privateDirectory(directory.get(),concrete) ||
       !base::detail::heldName(parent.get(),detail::appLeaf,concrete))return {S::unsafe,{}};
    return base::runAct(directory.get(),action,stop);
} catch(...) {return {base::Status::io,{}};}

#if defined(VOXGLEAM_ENABLE_MAC_TIMELINE_PROJECT_PILOT) && VOXGLEAM_ENABLE_MAC_TIMELINE_PROJECT_PILOT
namespace product=mac_timeline_project_controller;
// UI thread, after Workbench rechecks the same explicitly requested page and
// previously released Rack and Analysis routes. Writer and reader capability
// use this identical Project key/catalog; never construct either from WAVs.
[[nodiscard]] inline std::unique_ptr<product::Workspace> mount(const base::Project& loaded,const Worker& worker
#if defined(VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW) && VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW
                                                                      ,std::function<std::shared_ptr<void>()> fence
#endif
                                                                      ) {
    static std::atomic<timeline::Id> owner{0};
    auto seen=owner.load();
    for(;;) {
        if(seen==std::numeric_limits<timeline::Id>::max())return {};
        if(owner.compare_exchange_weak(seen,seen+1))break;
    }
    product::Workspace::Init config;
    config.project=loaded.key;config.freshOwner=seen+1;
    config.catalog=loaded.catalog;config.enqueue=worker.queue();
#if defined(VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW) && VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW
    config.beforeAuditionChange=std::move(fence);
#endif
    return product::Workspace::create(std::move(config));
}
#endif
}
#endif
