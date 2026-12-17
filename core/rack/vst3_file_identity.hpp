#pragma once
#include "core/recording/checkpoint_sha256.hpp"
#include <algorithm>
#include <array>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__APPLE__) || defined(__linux__)
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __APPLE__
#include <sys/mount.h>
#endif
#endif

namespace voxgleam::rack::scan::identity {
namespace fs=std::filesystem;
using Digest=std::array<std::uint8_t,32>;
enum class Layout { windowsX64Own,macArm64Own };
enum class Role : unsigned { binary,plist,pkgInfo,codeResources,count };
constexpr std::uint64_t binaryLimit=256ull*1024*1024, metadataLimit=1024ull*1024;

struct File {
    std::uint64_t bytes{};
    Digest sha256{};
    bool operator==(const File&) const=default;
};
struct BuildRoster {
    Layout layout{};
    // This roster must be supplied from independently trusted build output,
    // never from the selected bundle, cached scan reply, or an imported scene.
    std::array<std::optional<File>,static_cast<unsigned>(Role::count)> files{};
    bool operator==(const BuildRoster&) const=default;
    std::optional<File>& operator[](Role role) noexcept { return files[static_cast<unsigned>(role)]; }
    const std::optional<File>& operator[](Role role) const noexcept { return files[static_cast<unsigned>(role)]; }
};

namespace detail {
inline bool localExact(const fs::path& path) {
    if (!path.is_absolute() || path!=path.lexically_normal()) return false;
#ifdef _WIN32
    const auto root=path.root_name().native();
    if (root.size()!=2 || root[1]!=L':' || !((root[0]>=L'A' && root[0]<=L'Z') ||
                        (root[0]>=L'a' && root[0]<=L'z')) ||
        ::GetDriveTypeW(path.root_path().c_str())!=DRIVE_FIXED) return false;
    // No junction, redirecting ancestor, alternate stream, or device path.
    auto prefix=path.root_path();
    for (const auto& part:path.relative_path()) {
        if (part.native().find(L':')!=std::wstring::npos) return false;
        prefix/=part;
        const auto attributes=::GetFileAttributesW(prefix.c_str());
        if (attributes==INVALID_FILE_ATTRIBUTES || attributes&FILE_ATTRIBUTE_REPARSE_POINT) return false;
    }
#elif defined(__APPLE__)
    auto prefix=path.root_path();
    for (const auto& part:path.relative_path()) {
        prefix/=part;
        struct stat at{};
        if (::lstat(prefix.c_str(),&at)!=0 || S_ISLNK(at.st_mode)) return false;
    }
    struct statfs volume{};
    if (::statfs(path.c_str(),&volume)!=0 || !(volume.f_flags&MNT_LOCAL)) return false;
#endif
    return fs::canonical(path)==path;
}
inline bool known(const BuildRoster& expected) noexcept {
    if (!expected[Role::binary]) return false;
    switch (expected.layout) {
        case Layout::windowsX64Own:
            if (expected[Role::plist] || expected[Role::pkgInfo] || expected[Role::codeResources]) return false;
            break;
        case Layout::macArm64Own:
            if (!expected[Role::plist]) return false;
            break;
        default: return false;
    }
    for (unsigned i=0;i<expected.files.size();++i) {
        const auto& file=expected.files[i];
        if (file && (!file->bytes || file->bytes>(i==0?binaryLimit:metadataLimit) ||
            std::none_of(file->sha256.begin(),file->sha256.end(),[](auto x){return x!=0;}))) return false;
    }
    return true;
}

struct Paths {
    std::array<fs::path,4> files;
    std::array<fs::path,4> directories;
};
inline Paths paths(Layout layout) {
    if (layout==Layout::windowsX64Own)
        return Paths{{"Contents/x86_64-win/VoxGleam.vst3",{},{},{}},{"Contents","Contents/x86_64-win",{},{}}};
    return Paths{{"Contents/MacOS/VoxGleam","Contents/Info.plist","Contents/PkgInfo","Contents/_CodeSignature/CodeResources"},
                 {"Contents","Contents/MacOS","Contents/Resources","Contents/_CodeSignature"}};
}

inline std::optional<unsigned> inventory(const fs::path& root,const Paths& paths,const BuildRoster& expected) {
    if (root.filename()!="VoxGleam.vst3" || !localExact(root) ||
        !fs::is_directory(fs::symlink_status(root))) return {};
    unsigned mask=0;
    for (const auto& row:fs::recursive_directory_iterator(root)) {
        const auto relative=row.path().lexically_relative(root);
        const auto state=row.symlink_status();
#ifdef _WIN32
        const auto attributes=::GetFileAttributesW(row.path().c_str());
        if (attributes==INVALID_FILE_ATTRIBUTES || attributes&FILE_ATTRIBUTE_REPARSE_POINT) return {};
#endif
        const bool isDirectory=fs::is_directory(state);
        if (!isDirectory && !fs::is_regular_file(state)) return {};
        const auto& possibilities=isDirectory?paths.directories:paths.files;
        const auto it=std::find(possibilities.begin(),possibilities.end(),relative);
        if (it==possibilities.end() || it->empty()) return {};
        const auto index=static_cast<unsigned>(it-possibilities.begin());
        const auto bit=1u<<(index+(isDirectory?4:0));
        if ((mask&bit) || (!isDirectory && !expected.files[index])) return {};
        mask|=bit;
    }
    for (unsigned i=0;i<expected.files.size();++i)
        if (expected.files[i] && !(mask&(1u<<i))) return {};
    return mask;
}

inline std::string hex(const Digest& digest) {
    std::string text;
    text.reserve(2*digest.size());
    for (auto byte:digest) {
        constexpr char alphabet[]="0123456789abcdef";
        text+=alphabet[byte>>4]; text+=alphabet[byte&15];
    }
    return text;
}

inline bool fileMatches(const fs::path& path,const File& expected) {
    if (!localExact(path) || !fs::is_regular_file(fs::symlink_status(path))) return false;
    recording::recovery::Sha256 sha;
    std::array<char,64*1024> chunk{};
    auto remaining=expected.bytes;
#ifdef _WIN32
    struct Image {
        HANDLE h;
        ~Image() { if (h!=INVALID_HANDLE_VALUE) ::CloseHandle(h); }
    } image{::CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr)};
    BY_HANDLE_FILE_INFORMATION start{},end{};
    if (image.h==INVALID_HANDLE_VALUE || ::GetFileType(image.h)!=FILE_TYPE_DISK ||
        !::GetFileInformationByHandle(image.h,&start) ||
        start.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT) ||
        start.nNumberOfLinks!=1 ||
        (std::uint64_t(start.nFileSizeHigh)<<32|start.nFileSizeLow)!=expected.bytes) return false;
    DWORD n{};
    while (remaining) {
        const auto target=static_cast<DWORD>((std::min)(remaining,std::uint64_t(chunk.size())));
        if (!::ReadFile(image.h,chunk.data(),target,&n,nullptr) || n!=target) return false;
        sha.update({chunk.data(),n});
        remaining-=n;
    }
    if (!::ReadFile(image.h,chunk.data(),1,&n,nullptr) || n || !::GetFileInformationByHandle(image.h,&end) ||
        start.nFileSizeHigh!=end.nFileSizeHigh || start.nFileSizeLow!=end.nFileSizeLow || end.nNumberOfLinks!=1 ||
        ::CompareFileTime(&start.ftLastWriteTime,&end.ftLastWriteTime)!=0) return false;
#elif defined(__APPLE__) || defined(__linux__)
    struct Image {
        int fd;
        ~Image() { if (fd>=0) ::close(fd); }
    } image{::open(path.c_str(),O_RDONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK)};
    struct stat start{},end{},atPath{};
    if (image.fd<0 || ::fstat(image.fd,&start)!=0 || !S_ISREG(start.st_mode) || start.st_nlink!=1 ||
        start.st_size<=0 || static_cast<std::uint64_t>(start.st_size)!=expected.bytes) return false;
    while (remaining) {
        const auto target=static_cast<std::size_t>((std::min)(remaining,std::uint64_t(chunk.size())));
        const auto n=::read(image.fd,chunk.data(),target);
        if (n<0 && errno==EINTR) continue;
        if (n<=0) return false;
        sha.update({chunk.data(),static_cast<std::size_t>(n)});
        remaining-=static_cast<std::size_t>(n);
    }
    bool ended=false;
    for (;;) {
        const auto result=::read(image.fd,chunk.data(),1);
        if (result<0 && errno==EINTR) continue;
        ended=result==0;
        break;
    }
    const auto same=[&](const struct stat& s) {
#ifdef __APPLE__
        const auto before=start.st_mtimespec,after=s.st_mtimespec;
        const auto beforeChange=start.st_ctimespec,afterChange=s.st_ctimespec;
#else
        const auto before=start.st_mtim,after=s.st_mtim;
        const auto beforeChange=start.st_ctim,afterChange=s.st_ctim;
#endif
        return S_ISREG(s.st_mode) && s.st_nlink==1 && start.st_dev==s.st_dev && start.st_ino==s.st_ino &&
            start.st_size==s.st_size && before.tv_sec==after.tv_sec && before.tv_nsec==after.tv_nsec &&
            beforeChange.tv_sec==afterChange.tv_sec && beforeChange.tv_nsec==afterChange.tv_nsec;
    };
    if (!ended || ::fstat(image.fd,&end)!=0 || ::lstat(path.c_str(),&atPath)!=0 ||
        !same(end) || !same(atPath)) return false;
#else
    return false;
#endif
    return localExact(path) && sha.digest()==hex(expected.sha256);
}
}

// Data-only check of an explicitly selected single first-party package against
// the independent build roster. Do not call on an audio/UI thread. This does
// not interpret PE/Mach-O/plist contents, validate a publisher/signature,
// pin future file accesses, run a worker, or authorize any load.
class Selection {
public:
    [[nodiscard]] static std::optional<Selection> verify(const fs::path& picked,
                                                         const BuildRoster& trusted) try {
        if (!detail::known(trusted)) return {};
        const auto paths=detail::paths(trusted.layout);
        const auto before=detail::inventory(picked,paths,trusted);
        if (!before) return {};
        for (unsigned i=0;i<trusted.files.size();++i)
            if (trusted.files[i] && !detail::fileMatches(picked/paths.files[i],*trusted.files[i])) return {};
        if (detail::inventory(picked,paths,trusted)!=before) return {};
        return Selection(picked,trusted,*before);
    } catch (...) { return {}; }

    [[nodiscard]] const fs::path& exactModule() const noexcept { return picked_; }
    [[nodiscard]] const Digest& binaryDigest() const noexcept { return roster_[Role::binary]->sha256; }
    bool operator==(const Selection&) const=default;

private:
    Selection(fs::path path,BuildRoster roster,unsigned mask):picked_(std::move(path)),
        roster_(std::move(roster)),mask_(mask) {}
    fs::path picked_;
    BuildRoster roster_;
    unsigned mask_{};
};
}
