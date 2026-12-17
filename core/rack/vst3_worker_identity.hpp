#pragma once
#include "core/rack/vst3_install_manifest.hpp"

#ifdef __linux__
#include <linux/magic.h>
#include <sys/vfs.h>
#endif

namespace voxgleam::rack::scan::install {
namespace fs=std::filesystem;

enum class WorkerCheck { byteMatch, differentManifest, invalidRoot, invalidWorker, changedDuringRead };

namespace local_worker {
struct Node {
    std::uint64_t volume{},fileIndex{};
    bool operator==(const Node&) const=default;
};

inline std::optional<Node> observe(const fs::path& path,bool directory) try {
    if (!identity::detail::localExact(path)) return {};
#ifdef _WIN32
    struct Observed {
        HANDLE h;
        ~Observed() {if (h!=INVALID_HANDLE_VALUE) ::CloseHandle(h);}
    } selected{::CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES,
         FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,
         FILE_FLAG_OPEN_REPARSE_POINT|(directory?FILE_FLAG_BACKUP_SEMANTICS:0),nullptr)};
    BY_HANDLE_FILE_INFORMATION facts{};
    if (selected.h==INVALID_HANDLE_VALUE || ::GetFileType(selected.h)!=FILE_TYPE_DISK ||
        !::GetFileInformationByHandle(selected.h,&facts) ||
        facts.dwFileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_OFFLINE) ||
        bool(facts.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)!=directory ||
        (!directory && facts.nNumberOfLinks!=1)) return {};
    const auto fileIndex=(std::uint64_t(facts.nFileIndexHigh)<<32)|facts.nFileIndexLow;
    if (!facts.dwVolumeSerialNumber || !fileIndex) return {};
    return Node{facts.dwVolumeSerialNumber,fileIndex};
#elif defined(__APPLE__) || defined(__linux__)
    struct stat facts{};
    if (::lstat(path.c_str(),&facts)!=0 || !facts.st_ino ||
        (directory?!S_ISDIR(facts.st_mode):(!S_ISREG(facts.st_mode) || facts.st_nlink!=1))) return {};
#ifdef __APPLE__
#ifdef UF_DATALESS
    if (facts.st_flags&UF_DATALESS) return {};
#endif
#else
    // Linux development proof only: do not claim knowledge of arbitrary
    // mounted filesystems (network, overlay and FUSE stay outside this check).
    struct statfs volume{};
    if (::statfs(path.c_str(),&volume)!=0 ||
        (volume.f_type!=EXT4_SUPER_MAGIC && volume.f_type!=TMPFS_MAGIC &&
         volume.f_type!=XFS_SUPER_MAGIC)) return {};
#endif
    return Node{static_cast<std::uint64_t>(facts.st_dev),static_cast<std::uint64_t>(facts.st_ino)};
#else
    return {};
#endif
} catch (...) { return {}; }
} // namespace local_worker

// Compare the literal worker slot beneath the directory chosen by the user.
// No fallback, discovery, search path, executable parsing, output path/handle,
// scan ticket, or authorization. Compare observed file/root identity around
// the read; no guarantee against hostile replace-and-restore races or changes
// after this returns. Another owner must independently validate any use later.
[[nodiscard]] inline WorkerCheck checkInstalledWorkerBytes(const fs::path& chosenInstallRoot,
                   const LayoutManifest& layout,const Digest& reviewedManifestSha256) noexcept try {
    if (layout.manifestSha256()!=reviewedManifestSha256) return WorkerCheck::differentManifest;
    const auto worker=layout.workerDeclaration(); // fixed relative slot from the same parsed manifest
    if (worker.declaredInManifestSha256!=reviewedManifestSha256) return WorkerCheck::differentManifest;

    if (!chosenInstallRoot.is_absolute() || chosenInstallRoot==chosenInstallRoot.root_path())
        return WorkerCheck::invalidRoot;
#ifndef _WIN32
    if (chosenInstallRoot.native().starts_with("//")) return WorkerCheck::invalidRoot;
#endif
    const auto root=local_worker::observe(chosenInstallRoot,true);
    if (!root) return WorkerCheck::invalidRoot;

    const auto relative=fs::path(worker.packageRelativePath);
    if (relative.empty() || relative.has_root_path() || relative!=relative.lexically_normal() ||
        std::any_of(relative.begin(),relative.end(),[](const fs::path& piece){return piece=="..";}))
        return WorkerCheck::invalidWorker;
    const auto slot=chosenInstallRoot/relative;
    const auto before=local_worker::observe(slot,false);
    if (!before || before->volume!=root->volume ||
        !identity::detail::fileMatches(slot,worker.expectedImage)) return WorkerCheck::invalidWorker;
    if (local_worker::observe(slot,false)!=before || local_worker::observe(chosenInstallRoot,true)!=root)
        return WorkerCheck::changedDuringRead;
    return WorkerCheck::byteMatch;
} catch (...) {
    return WorkerCheck::invalidWorker;
}
}
