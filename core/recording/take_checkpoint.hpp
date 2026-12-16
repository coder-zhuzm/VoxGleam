#pragma once
#include "checkpoint_sha256.hpp"
#include "core/use_case/publish.hpp"
#include <cstdio>
#include <fstream>
#include <string_view>
#include <stdexcept>
#if defined(__APPLE__)
#include <fcntl.h>
#include <unistd.h>
#endif

namespace voxgleam::recording::recovery {
namespace fs=std::filesystem;
inline constexpr auto checkpointName="take.checkpoint";
inline constexpr auto pendingName="take.checkpoint.pending";

inline void syncFile(const fs::path& path) {
#if defined(_WIN32)
    const auto h=::CreateFileW(path.c_str(),GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                               nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    if(h==INVALID_HANDLE_VALUE) throw std::runtime_error("cannot open recovery checkpoint file");
    BY_HANDLE_FILE_INFORMATION info{};
    const auto ok=::GetFileInformationByHandle(h,&info)
        && !(info.dwFileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY))
        && ::FlushFileBuffers(h);
    ::CloseHandle(h);
    if(!ok) throw std::runtime_error("cannot sync recovery checkpoint file");
#elif defined(__unix__) || defined(__APPLE__)
    const int fd=::open(path.c_str(),O_WRONLY|O_NOFOLLOW|O_CLOEXEC);
    if(fd<0) throw std::runtime_error("cannot open recovery checkpoint file");
    int result;
    do { result=::fsync(fd); } while(result<0 && errno==EINTR);
    (void)::close(fd);
    if(result!=0) throw std::runtime_error("cannot sync recovery checkpoint file");
#else
    throw std::runtime_error("recovery checkpoints unsupported");
#endif
}

inline void replaceCheckpoint(const fs::path& pending, const fs::path& official) {
#if defined(_WIN32)
    if(!::MoveFileExW(pending.c_str(),official.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
        throw std::runtime_error("cannot replace recovery checkpoint");
#elif defined(__unix__) || defined(__APPLE__)
    if(::rename(pending.c_str(),official.c_str())!=0)
        throw std::runtime_error("cannot replace recovery checkpoint");
#else
    throw std::runtime_error("recovery checkpoints unsupported");
#endif
}

inline void reserveTakeIdentity(app::detail::Batch& batch) {
    const auto common=batch.stage.filename().string();
    constexpr std::string_view prefix=".voxgleam-pending-";
    if(!common.starts_with(prefix)) throw std::runtime_error("invalid temporary take identity");
    auto renamed=batch.stage.parent_path()/(".voxgleam-take-"+common.substr(prefix.size()));
    app::detail::renameNoReplace(batch.stage,renamed);
    batch.stage.swap(renamed);
#if !defined(_WIN32)
    fs::permissions(batch.stage,fs::perms::owner_all,fs::perm_options::replace);
#endif
    // Register both names with Batch for its existing graceful cleanup.
    (void)batch.create(checkpointName);
    (void)batch.create(pendingName);
}

inline void persist(const fs::path& directory, const std::string& body) {
    Sha256 checksum;
    checksum.update(body);
    const auto pending=directory/pendingName;
    std::ofstream record(pending,std::ios::binary | std::ios::trunc);
    record.exceptions(std::ios::failbit | std::ios::badbit);
    record<<body<<"seal "<<checksum.digest()<<'\n';
    record.close();
    syncFile(pending);
    replaceCheckpoint(pending,directory/checkpointName);
}
}
