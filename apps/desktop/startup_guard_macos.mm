#include "apps/desktop/startup_guard.hpp"
#include "apps/desktop/startup_guard_macos_policy.hpp"
#import <AppKit/AppKit.h>
#include <array>
#include <atomic>
#include <bsm/libbsm.h>
#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <limits.h>
#include <mach/mach.h>
#include <mach/task_info.h>
#include <optional>
#include <pwd.h>
#include <sys/acl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

namespace voxgleam::desktop::singleton {
namespace {
namespace policy=mac_policy;

class Descriptor {
public:
    explicit Descriptor(int fd=-1) noexcept : fd_(fd) {}
    ~Descriptor() { if (fd_>=0) ::close(fd_); }
    Descriptor(const Descriptor&)=delete;
    Descriptor& operator=(const Descriptor&)=delete;
    Descriptor(Descriptor&& other) noexcept : fd_(std::exchange(other.fd_,-1)) {}
    Descriptor& operator=(Descriptor&& other) noexcept {
        if (this!=&other) {
            if (fd_>=0) ::close(fd_);
            fd_=std::exchange(other.fd_,-1);
        }
        return *this;
    }
    int get() const noexcept { return fd_; }
    explicit operator bool() const noexcept { return fd_>=0; }
private:
    int fd_;
};

bool noExtendedGrant(int fd) noexcept {
    auto acl=::acl_get_fd_np(fd,ACL_TYPE_EXTENDED);
    if (acl==nullptr) return errno==ENOENT;
    bool safe=false;
    auto next=ACL_FIRST_ENTRY;
    for (;;) {
        acl_entry_t entry{};
        if (::acl_get_entry(acl,next,&entry)!=0) {
            // Darwin returns EINVAL at end of an otherwise valid list.
            safe=errno==EINVAL;
            break;
        }
        acl_tag_t tag{};
        if (::acl_get_tag_type(entry,&tag)!=0 || tag!=ACL_EXTENDED_DENY) break;
        next=ACL_NEXT_ENTRY;
    }
    ::acl_free(acl);
    return safe;
}

bool directoryOK(int fd, uid_t uid, bool privateMode=false) noexcept {
    struct stat st{};
    struct statfs fs{};
    return ::fstat(fd,&st)==0 && S_ISDIR(st.st_mode) && st.st_uid==uid &&
           (st.st_mode&(privateMode?077:022))==0 && noExtendedGrant(fd) &&
           ::fstatfs(fd,&fs)==0 && (fs.f_flags&MNT_LOCAL)!=0;
}

constexpr int directoryFlags=O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW;
Descriptor childDirectory(int parent,const char* name,uid_t uid,bool create,bool privateMode=false) noexcept {
    if (create && ::mkdirat(parent,name,0700)!=0 && errno!=EEXIST) return Descriptor{};
    Descriptor directory(::openat(parent,name,directoryFlags));
    if (!directory || !directoryOK(directory.get(),uid,privateMode)) return Descriptor{};
    return directory;
}

Descriptor openPrivateDirectory(uid_t uid) noexcept {
    // Resolve the effective account record, not argv or the HOME environment.
    struct passwd account{};
    struct passwd* found=nullptr;
    std::array<char,16384> workspace{};
    if (::getpwuid_r(uid,&account,workspace.data(),workspace.size(),&found)!=0 ||
        found==nullptr || account.pw_uid!=uid || account.pw_dir==nullptr || account.pw_dir[0]!='/') return Descriptor{};
    Descriptor home(::open(account.pw_dir,directoryFlags));
    if (!home || !directoryOK(home.get(),uid)) return Descriptor{};
    auto library=childDirectory(home.get(),"Library",uid,false);
    if (!library) return Descriptor{};
    auto support=childDirectory(library.get(),"Application Support",uid,true);
    if (!support) return Descriptor{};
    // A persistent app-private directory: no cache cleaner or /tmp fallback.
    return childDirectory(support.get(),"VoxGleam Startup",uid,true,true);
}

bool lockMetadata(const struct stat& s,uid_t uid) noexcept {
    return S_ISREG(s.st_mode) && s.st_uid==uid && (s.st_mode&07777)==0600 &&
           s.st_nlink==1 && s.st_size==0;
}
bool boundFile(int dir,const char* name,int fd,uid_t uid) noexcept {
    struct stat entry{}, openFd{};
    return ::fstatat(dir,name,&entry,AT_SYMLINK_NOFOLLOW)==0 && ::fstat(fd,&openFd)==0 &&
           entry.st_dev==openFd.st_dev && entry.st_ino==openFd.st_ino &&
           lockMetadata(entry,uid) && lockMetadata(openFd,uid);
}
Descriptor openLock(int dir,const char* name,uid_t uid) noexcept {
    constexpr int flags=O_RDWR|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK;
    auto fd=Descriptor(::openat(dir,name,flags|O_CREAT|O_EXCL,0600));
    if (!fd && errno==EEXIST) {
        struct stat s{};
        if (::fstatat(dir,name,&s,AT_SYMLINK_NOFOLLOW)!=0 || !lockMetadata(s,uid)) return Descriptor{};
        fd=Descriptor(::openat(dir,name,flags));
    }
    if (!fd || !boundFile(dir,name,fd.get(),uid) || !noExtendedGrant(fd.get())) return Descriptor{};
    return fd;
}

struct flock wholeFile() noexcept {
    struct flock lock{};
    lock.l_type=F_WRLCK;
    lock.l_whence=SEEK_SET;
    return lock;
}
pid_t lockOwner(int fd) noexcept {
    auto lock=wholeFile();
    if (::fcntl(fd,F_GETLK,&lock)!=0 || lock.l_type!=F_WRLCK) return -1;
    return lock.l_pid;
}

std::optional<policy::Identity> taskIdentity(mach_port_t taskName) noexcept {
    audit_token_t token{};
    mach_msg_type_number_t count=TASK_AUDIT_TOKEN_COUNT;
    if (::task_info(taskName,TASK_AUDIT_TOKEN,reinterpret_cast<task_info_t>(&token),&count)!=KERN_SUCCESS ||
        count!=TASK_AUDIT_TOKEN_COUNT) return {};
    // au_asid_t is signed on the native SDK. Reject unknown or reserved IDs.
    const auto session=audit_token_to_asid(token);
    if (session<=0) return {};
    return policy::Identity{audit_token_to_pid(token),audit_token_to_pidversion(token),
                            audit_token_to_ruid(token),audit_token_to_euid(token),
                            audit_token_to_auid(token),static_cast<std::uint32_t>(session)};
}
std::optional<policy::Identity> peerIdentity(pid_t pid) noexcept {
    mach_port_name_t name=MACH_PORT_NULL;
    // A task-name right only, never a debugger/task control port. No privacy
    // entitlement or fallback to an unverified sender if the OS rejects it.
    const auto result=::task_name_for_pid(mach_task_self(),pid,&name);
    std::optional<policy::Identity> identity;
    if (result==KERN_SUCCESS && MACH_PORT_VALID(name)) identity=taskIdentity(name);
    if (MACH_PORT_VALID(name)) ::mach_port_deallocate(mach_task_self(),name);
    return identity;
}

std::string canonical(NSURL* url, bool directory) {
    if (![url isFileURL]) return {};
    const auto* path=url.fileSystemRepresentation;
    if (path==nullptr || path[0]!='/') return {};
    std::array<char,PATH_MAX> resolved{};
    if (::realpath(path,resolved.data())==nullptr) return {};
    struct stat st{};
    if (::stat(resolved.data(),&st)!=0 || (directory ? !S_ISDIR(st.st_mode) : !S_ISREG(st.st_mode))) return {};
    return resolved.data();
}
std::string utf8(NSString* text) {
    const auto* value=text.UTF8String;
    return value==nullptr ? std::string{} : std::string(value);
}

Claim tryWake(Scope scope,int dir,const char* name,int fd,uid_t uid,
              const policy::Identity& own,NSBundle* currentBundle) {
    const auto owner=lockOwner(fd);
    if (owner<=1 || owner==own.pid) return Claim::existingUnreachable;
    const auto before=peerIdentity(owner);
    if (!before || !policy::qualifiesOwner(owner,own,*before)) return Claim::existingUnreachable;
    auto* peer=[NSRunningApplication runningApplicationWithProcessIdentifier:owner];
    if (peer==nil || peer.processIdentifier!=owner || [peer isTerminated] ||
        ![peer isFinishedLaunching] || peer.activationPolicy!=NSApplicationActivationPolicyRegular)
        return Claim::existingUnreachable;

    const auto expectedId=utf8(currentBundle.bundleIdentifier);
    const auto observedId=utf8(peer.bundleIdentifier);
    if (observedId!=expectedId) return Claim::existingUnreachable;
    const auto expectedPath=canonical(currentBundle.bundleURL,true);
    const auto expectedExec=canonical(currentBundle.executableURL,false);
    const auto observedPath=canonical(peer.bundleURL,true);
    const auto observedExec=canonical(peer.executableURL,false);
    const auto after=peerIdentity(owner);
    if (!after || !policy::sameLaunchTarget(scope,owner,own,*before,*after,
                   {expectedId,expectedPath,expectedExec},{observedId,observedPath,observedExec}) ||
        !boundFile(dir,name,fd,uid) || lockOwner(fd)!=owner || [peer isTerminated])
        return Claim::existingUnreachable;

    // No forced focus, external URL/arguments, or custom message is sent.
    // YES means AppKit accepted the request, not proved a raised window.
    return [peer activateWithOptions:static_cast<NSApplicationActivationOptions>(0)] ? Claim::existingNotified : Claim::existingUnreachable;
}

std::atomic_flag tried=ATOMIC_FLAG_INIT;
}

struct LaunchGuard::Impl {
    Descriptor held;
};
LaunchGuard::LaunchGuard()=default;
LaunchGuard::~LaunchGuard()=default;

Claim LaunchGuard::claim(Scope scope) noexcept {
    // POSIX record locks are process-based; don't reopen/close the same
    // inode on a second claim even through a new LaunchGuard object.
    if (tried.test_and_set(std::memory_order_relaxed)) return Claim::unavailable;
    @autoreleasepool {
        @try {
            try {
                if (![NSThread isMainThread]) return Claim::unavailable;
                const auto* id=policy::bundleId(scope);
                auto* bundle=NSBundle.mainBundle;
                const auto uid=::geteuid();
                const auto own=taskIdentity(mach_task_self());
                if (id==nullptr || utf8(bundle.bundleIdentifier)!=id || ::getuid()!=uid ||
                    !own || !policy::validLogin(*own,uid) || own->pid!=::getpid()) return Claim::unavailable;
                // One workbench per UID/product even across login contexts.
                // Only waking an existing owner requires matching audit IDs.
                const auto name=policy::lockName(scope);
                if (name.empty()) return Claim::unavailable;
                auto dir=openPrivateDirectory(uid);
                if (!dir) return Claim::unavailable;
                auto lock=openLock(dir.get(),name.c_str(),uid);
                if (!lock) return Claim::unavailable;
                auto range=wholeFile();
                if (::fcntl(lock.get(),F_SETLK,&range)!=0) {
                    const auto error=errno;
                    if (error!=EAGAIN && error!=EACCES) return Claim::unavailable;
                    return tryWake(scope,dir.get(),name.c_str(),lock.get(),uid,*own,bundle);
                }
                if (!boundFile(dir.get(),name.c_str(),lock.get(),uid)) return Claim::unavailable;
                impl_=std::make_unique<Impl>();
                impl_->held=std::move(lock);
                return Claim::primary;
            } catch (...) { return Claim::unavailable; }
        } @catch (NSException* failure) { (void)failure; return Claim::unavailable; }
    }
}
}