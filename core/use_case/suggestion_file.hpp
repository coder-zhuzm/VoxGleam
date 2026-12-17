#pragma once
// A single location picked explicitly by the user. Never opens a project,
// audio, URL, remote provider, or path described inside a proposal.
#include "core/use_case/suggestion_snapshot.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#if defined(__linux__) || defined(__APPLE__)
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#if defined(__linux__)
#include <sys/vfs.h>
#elif defined(__APPLE__)
#include <sys/mount.h>
#include <sys/resource.h>
#endif

namespace voxgleam::app::suggestion_file {
namespace fs=std::filesystem;
namespace suggestion=voxgleam::recommend::suggestion;

inline constexpr std::size_t maxBytes=4096;
enum class Status { loaded, cancelled, stale, unsafe, tooLarge, rejected, unreadable };
// Rejection hint, not a buffer or pathname. "parameter" only references
// a constant from the reader's whitelist. Lines are 1-based when known.
struct FileProblem {
    std::size_t line{};
    std::string_view parameter{};
    double low{},high{};
    suggestion::Hint hint{};
};
struct Result {
    Status status{Status::unreadable};
    suggestion::Error validation{suggestion::Error::syntax};
    std::string text; // Only returned after the schema has passed; never returned on errors.
    FileProblem problem{};
};

namespace detail {

inline bool stopped(const suggestion::Target& t) noexcept {
    return t.recording==suggestion::Transport::stopped && t.streaming==suggestion::Transport::stopped;
}

inline bool eligibleName(const fs::path& p) {
    if (!suggestion_snapshot::isNewJsonName(p) || p.lexically_normal()!=p) return false;
    auto count=0u;
    for (const auto& part:p.relative_path()) {
        const auto& component=part.native();
        if (++count>64 || component.empty() || part=="." || part==".." ||
            component.find(fs::path::value_type{})!=fs::path::string_type::npos ||
            component.find(static_cast<fs::path::value_type>(':'))!=fs::path::string_type::npos)
            return false;
#if defined(_WIN32)
        if (component.back()==L'.' || component.back()==L' ') return false;
#endif
    }
    return count!=0;
}

using Buffer=std::array<char,maxBytes+1>;

#if defined(_WIN32)
class Handle final {
public:
    explicit Handle(HANDLE value=INVALID_HANDLE_VALUE) noexcept : value_(value) {}
    Handle(Handle&& other) noexcept : value_(std::exchange(other.value_,INVALID_HANDLE_VALUE)) {}
    Handle(const Handle&)=delete;
    Handle& operator=(const Handle&)=delete;
    ~Handle() { if (value_!=INVALID_HANDLE_VALUE) (void)::CloseHandle(value_); }
    [[nodiscard]] HANDLE get() const noexcept { return value_; }
    explicit operator bool() const noexcept { return value_!=INVALID_HANDLE_VALUE; }
private:
    HANDLE value_;
};

inline bool keepOnDisk(DWORD flags) noexcept {
    constexpr DWORD recallOnOpen=0x00040000;
    constexpr DWORD recallOnData=0x00400000;
    return !(flags&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_OFFLINE|recallOnOpen|recallOnData));
}
inline bool sameFile(const BY_HANDLE_FILE_INFORMATION& a,const BY_HANDLE_FILE_INFORMATION& b) noexcept {
    return a.dwVolumeSerialNumber==b.dwVolumeSerialNumber && a.nFileIndexHigh==b.nFileIndexHigh &&
           a.nFileIndexLow==b.nFileIndexLow && a.nFileSizeHigh==b.nFileSizeHigh &&
           a.nFileSizeLow==b.nFileSizeLow && a.nNumberOfLinks==b.nNumberOfLinks &&
           a.dwFileAttributes==b.dwFileAttributes &&
           ::CompareFileTime(&a.ftLastWriteTime,&b.ftLastWriteTime)==0 &&
           ::CompareFileTime(&a.ftCreationTime,&b.ftCreationTime)==0;
}
inline bool info(HANDLE h,BY_HANDLE_FILE_INFORMATION& infoOut) noexcept {
    return ::GetFileType(h)==FILE_TYPE_DISK && ::GetFileInformationByHandle(h,&infoOut) &&
           keepOnDisk(infoOut.dwFileAttributes);
}

inline Status readPinned(const fs::path& path,Buffer& bytes,std::size_t& used) {
    const auto root=path.root_path();
    const auto drive=::GetDriveTypeW(root.c_str());
    if (drive!=DRIVE_FIXED && drive!=DRIVE_REMOVABLE && drive!=DRIVE_RAMDISK) return Status::unsafe;
    // Metadata checks never follow reparses; keep every parent handle without
    // delete/write sharing while selecting the leaf. This rejects junctions,
    // other inherited drive targets and a swap of a checked parent.
    const auto open=[](const fs::path& p,DWORD access) {
        return Handle(::CreateFileW(p.c_str(),access,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
                          FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_OPEN_NO_RECALL|FILE_FLAG_BACKUP_SEMANTICS,nullptr));
    };
    std::vector<Handle> parents;
    auto here=root;
    const auto lockDirectory=[&] {
        auto fd=open(here,FILE_READ_ATTRIBUTES);
        BY_HANDLE_FILE_INFORMATION entry{};
        if (!fd || !info(fd.get(),entry) || !(entry.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)) return false;
        parents.push_back(std::move(fd));
        return true;
    };
    if (!lockDirectory()) return Status::unsafe;
    for (const auto& name:path.parent_path().relative_path()) {
        here/=name;
        if (!lockDirectory()) return Status::unsafe;
    }
    const auto meta=open(path,FILE_READ_ATTRIBUTES);
    BY_HANDLE_FILE_INFORMATION before{},opened{},after{};
    if (!meta || !info(meta.get(),before) || (before.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY) ||
        before.nNumberOfLinks!=1) return Status::unsafe;
    if (before.nFileSizeHigh || before.nFileSizeLow>maxBytes) return Status::tooLarge;
    const auto file=open(path,GENERIC_READ);
    if (!file || !info(file.get(),opened) || !sameFile(before,opened)) return Status::unsafe;
    DWORD received=0;
    if (!::ReadFile(file.get(),bytes.data(),static_cast<DWORD>(bytes.size()),&received,nullptr) ||
        !info(file.get(),after) || !sameFile(before,after)) return Status::unreadable;
    if (received>maxBytes) return Status::tooLarge;
    if (received!=before.nFileSizeLow) return Status::unreadable;
    used=received;
    return Status::loaded;
}

#elif defined(__linux__) || defined(__APPLE__)
class Descriptor final {
public:
    explicit Descriptor(int value=-1) noexcept : value_(value) {}
    Descriptor(Descriptor&& other) noexcept : value_(std::exchange(other.value_,-1)) {}
    Descriptor& operator=(Descriptor&& other) noexcept {
        if (value_>=0) (void)::close(value_);
        value_=std::exchange(other.value_,-1);
        return *this;
    }
    Descriptor(const Descriptor&)=delete;
    ~Descriptor() { if (value_>=0) (void)::close(value_); }
    [[nodiscard]] int get() const noexcept { return value_; }
    explicit operator bool() const noexcept { return value_>=0; }
private:
    int value_;
};

inline bool localVolume(int fd) noexcept {
    struct statfs v{};
    if (::fstatfs(fd,&v)!=0) return false;
#if defined(__APPLE__)
    return (v.f_flags&MNT_LOCAL)!=0;
#else
    // Small native local filesystem allowlist. No FUSE, remote shares,
    // automount, procfs or user-provided provider is accessed for contents.
    switch (static_cast<unsigned long>(v.f_type)&0xffffffffUL) {
        case 0x0000ef53UL: // ext2/3/4
        case 0x58465342UL: // XFS
        case 0x9123683eUL: // Btrfs
        case 0x794c7630UL: // overlayfs
        case 0x01021994UL: // tmpfs
        case 0x858458f6UL: // ramfs
        case 0x2fc12fc1UL: // ZFS
        case 0xf2f52010UL: // F2FS
        case 0x00004d44UL: // FAT
        case 0x2011bab0UL: // exFAT
        case 0x7366746eUL: // kernel NTFS
            return true;
        default: return false;
    }
#endif
}
inline bool sameTime(const timespec& a,const timespec& b) noexcept {
    return a.tv_sec==b.tv_sec && a.tv_nsec==b.tv_nsec;
}
inline bool sameFile(const struct stat& a,const struct stat& b) noexcept {
    return a.st_dev==b.st_dev && a.st_ino==b.st_ino && a.st_size==b.st_size &&
           a.st_nlink==b.st_nlink && a.st_mode==b.st_mode &&
#if defined(__APPLE__)
           a.st_flags==b.st_flags && sameTime(a.st_mtimespec,b.st_mtimespec) &&
           sameTime(a.st_ctimespec,b.st_ctimespec);
#else
           sameTime(a.st_mtim,b.st_mtim) && sameTime(a.st_ctim,b.st_ctim);
#endif
}
inline bool eligibleEntry(const struct stat& s) noexcept {
    return S_ISREG(s.st_mode) && s.st_nlink==1 && s.st_size>=0
#if defined(__APPLE__) && defined(SF_DATALESS)
           && !(s.st_flags&SF_DATALESS)
#endif
           ;
}

#if defined(__APPLE__) && defined(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES) && defined(IOPOL_MATERIALIZE_DATALESS_FILES_OFF) && defined(SF_DATALESS)
struct NoMaterialize final {
    int previous=::getiopolicy_np(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES,IOPOL_SCOPE_THREAD);
    bool ready=previous>=0 && ::setiopolicy_np(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES,IOPOL_SCOPE_THREAD,
                                              IOPOL_MATERIALIZE_DATALESS_FILES_OFF)==0;
    ~NoMaterialize() {
        if (ready) (void)::setiopolicy_np(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES,IOPOL_SCOPE_THREAD,previous);
    }
};

inline bool underMount(std::string_view path,std::string_view mount) noexcept {
    const auto fold=[](char c){return c>='A' && c<='Z'?static_cast<char>(c+'a'-'A'):c;};
    if (path.size()<mount.size() || mount.empty()) return false;
    for (std::size_t i=0;i<mount.size();++i) if (fold(path[i])!=fold(mount[i])) return false;
    return path.size()==mount.size() || mount=="/" || path[mount.size()]=='/';
}
inline bool localMountTable(std::string_view path) {
    for (const auto* root:{"/net","/Network","/home"})
        if (underMount(path,root)) return false;
    const auto count=::getfsstat(nullptr,0,MNT_NOWAIT);
    if (count<=0 || count>4096) return false;
    std::vector<struct statfs> mounts(static_cast<std::size_t>(count)+16);
    const auto listed=::getfsstat(mounts.data(),static_cast<int>(mounts.size()*sizeof(struct statfs)),MNT_NOWAIT);
    if (listed<=0 || static_cast<std::size_t>(listed)>=mounts.size()) return false;
    for (int n=0;n<listed;++n) {
        const auto& mount=mounts[static_cast<std::size_t>(n)];
        if ((mount.f_flags&MNT_LOCAL)==0 && underMount(path,mount.f_mntonname)) return false;
    }
    return true;
}
#endif

inline Status readPinned(const fs::path& path,Buffer& bytes,std::size_t& used) {
#if defined(__linux__) && defined(O_PATH)
    constexpr int dirFlags=O_PATH|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC;
#elif defined(__APPLE__) && defined(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES) && defined(SF_DATALESS) && defined(O_NOFOLLOW_ANY)
    const NoMaterialize policy;
    if (!policy.ready || !localMountTable(path.native())) return Status::unsafe;
    constexpr int dirFlags=O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK;
#else
    (void)path; (void)bytes; (void)used;
    return Status::unsafe;
#endif
#if (defined(__linux__) && defined(O_PATH)) || \
    (defined(__APPLE__) && defined(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES) && defined(IOPOL_MATERIALIZE_DATALESS_FILES_OFF) && defined(SF_DATALESS) && defined(O_NOFOLLOW_ANY))
    Descriptor parent(::open("/",dirFlags));
    if (!parent || !localVolume(parent.get())) return Status::unsafe;
    for (const auto& name:path.parent_path().relative_path()) {
        Descriptor next(::openat(parent.get(),name.c_str(),dirFlags));
        if (!next || !localVolume(next.get())) return Status::unsafe;
        parent=std::move(next);
    }
    const auto leaf=path.filename();
    struct stat before{},opened{},after{},stillNamed{};
    if (::fstatat(parent.get(),leaf.c_str(),&before,AT_SYMLINK_NOFOLLOW)!=0 || !eligibleEntry(before))
        return Status::unsafe;
    if (static_cast<std::uintmax_t>(before.st_size)>maxBytes) return Status::tooLarge;
#if defined(__linux__)
    // O_PATH validates the candidate's mount without opening file data.
    const Descriptor proof(::openat(parent.get(),leaf.c_str(),O_PATH|O_NOFOLLOW|O_CLOEXEC));
    struct stat checked{};
    if (!proof || !localVolume(proof.get()) || ::fstat(proof.get(),&checked)!=0 || !sameFile(before,checked))
        return Status::unsafe;
#endif
    const Descriptor file(::openat(parent.get(),leaf.c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK|O_NOCTTY));
    if (!file || !localVolume(file.get()) || ::fstat(file.get(),&opened)!=0 || !sameFile(before,opened))
        return Status::unsafe;

    while (used<bytes.size()) {
        const auto next=::read(file.get(),bytes.data()+used,bytes.size()-used);
        if (next<0) return Status::unreadable;
        if (next==0) break;
        used+=static_cast<std::size_t>(next);
    }
    if (used>maxBytes) return Status::tooLarge;
    if (::fstat(file.get(),&after)!=0 || ::fstatat(parent.get(),leaf.c_str(),&stillNamed,AT_SYMLINK_NOFOLLOW)!=0 ||
        !sameFile(before,after) || !sameFile(before,stillNamed) ||
        used!=static_cast<std::size_t>(before.st_size)) return Status::unreadable;
    return Status::loaded;
#endif
}
#else
inline Status readPinned(const fs::path&,Buffer&,std::size_t&) { return Status::unsafe; }
#endif

} // namespace detail

// Validate against a copy of the current offline draft. Only the Panel's
// existing Review::stage can show a ticket; this reader has no Apply or I/O
// beyond the bounded read of the chosen path.
template <typename Current>
[[nodiscard]] Result readChosen(const fs::path& picked,const suggestion::Target& target,Current&& current) {
    if (picked.empty()) return {Status::cancelled,{},{}};
    try {
        if (!detail::eligibleName(picked)) return {Status::unsafe,{},{}};
        const auto revision=target.revision;
        const auto unchanged=target.params;
        if (!current() || !detail::stopped(target)) return {Status::stale,{},{}};
        detail::Buffer bytes{};
        std::size_t used{};
        const auto read=detail::readPinned(picked,bytes,used);
        if (read!=Status::loaded) return {read,{},{}};
        if (!current() || !detail::stopped(target) || target.revision!=revision || target.params!=unchanged)
            return {Status::stale,{},{}};
        // The file command accepts bare JSON, not JSON fences or BOM. The
        // whitelist's lexical alphabet is ASCII; reject NUL/control padding
        // before converting the successful input to a desktop String.
        const std::string_view text(bytes.data(),used);
        const auto first=text.find_first_not_of(" \t\r\n");
        for (const unsigned char c:text)
            if ((c<0x20 && c!='\t' && c!='\r' && c!='\n') || c>0x7e)
                return {Status::rejected,suggestion::Error::syntax,{}};
        if (first==std::string_view::npos || text[first]!='{')
            return {Status::rejected,suggestion::Error::syntax,{}};
        auto candidate=unchanged;
        suggestion::detail::Reader reader(text);
        const auto validated=reader.read(candidate);
        if (validated!=suggestion::Error::ok) {
            const auto hint=reader.problem(validated);
            FileProblem issue;
            // Count LF, CRLF, or bare CR as one physical new line. No raw
            // text, rejected value, unknown key, offset or path is returned.
            if (hint.length && hint.offset<text.size() && hint.length<=text.size()-hint.offset) {
                issue={1,hint.parameter,hint.low,hint.high,hint.hint};
                for (std::size_t i=0;i<hint.offset;++i)
                    if (text[i]=='\n' || (text[i]=='\r' && text[i+1]!='\n')) ++issue.line;
            }
            return {Status::rejected,validated,{},issue};
        }
        return {Status::loaded,suggestion::Error::ok,std::string(text)};
    } catch (...) { return {}; }
}

} // namespace voxgleam::app::suggestion_file
