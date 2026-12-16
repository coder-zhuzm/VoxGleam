#include "apps/suggestion-loopback/inherited_pipe_evidence.hpp"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__APPLE__) || defined(__linux__)
#include <fcntl.h>
#include <sys/stat.h>
#include <limits>
#endif

namespace voxgleam::recommend::loopback::rendezvous {

DescriptorObservation observeExistingPipe(OpaqueDescriptor descriptor) noexcept {
#if defined(_WIN32)
    const auto handle=reinterpret_cast<HANDLE>(descriptor);
    if (!handle || handle==INVALID_HANDLE_VALUE || ::GetFileType(handle)!=FILE_TYPE_PIPE)
        return {};
    DWORD inheritance=0,pipeFlags=0;
    if (!::GetHandleInformation(handle,&inheritance) ||
        !::GetNamedPipeInfo(handle,&pipeFlags,nullptr,nullptr,nullptr) ||
        (pipeFlags&PIPE_TYPE_MESSAGE)!=0) return {};
    // Anonymous pipes use an internal named-pipe implementation on Windows.
    // Type/info alone do not attest CreatePipe provenance, directional access,
    // an allowlisted inheritance or a live approved process instance.
    return {true,(inheritance&HANDLE_FLAG_INHERIT)==0,PipeAccess::unavailable,false,0,0};
#elif defined(__APPLE__) || defined(__linux__)
    if (descriptor<3 || descriptor>static_cast<OpaqueDescriptor>((std::numeric_limits<int>::max)()))
        return {}; // Never interpret arbitrary stdin/stdout/stderr as the rendezvous.
    const auto fd=static_cast<int>(descriptor);
    struct stat data{};
    if (::fstat(fd,&data)!=0 || !S_ISFIFO(data.st_mode)) return {};
    const int inherit=::fcntl(fd,F_GETFD),access=::fcntl(fd,F_GETFL);
    if (inherit<0 || access<0) return {};
    const auto mode=access&O_ACCMODE;
    if (mode!=O_RDONLY && mode!=O_WRONLY) return {};
    const auto direction=mode==O_RDONLY?PipeAccess::readOnly:PipeAccess::writeOnly;
    return {true,(inherit&FD_CLOEXEC)!=0,direction,(access&O_NONBLOCK)!=0,
            static_cast<std::uintmax_t>(data.st_dev),static_cast<std::uintmax_t>(data.st_ino)};
#else
    (void)descriptor;
    return {};
#endif
}

PairObservation observeOriginalPair(OpaqueDescriptor reader,OpaqueDescriptor writer) noexcept {
    if (reader==writer) return PairObservation::rejected;
    const auto read=observeExistingPipe(reader);
    const auto write=observeExistingPipe(writer);
    if (!read.bytePipe || !write.bytePipe || !read.nonInheritable || !write.nonInheritable)
        return PairObservation::rejected;
    if (read.access==PipeAccess::unavailable || write.access==PipeAccess::unavailable ||
        !read.inode || !write.inode) return PairObservation::unavailable;
    if (read.access!=PipeAccess::readOnly || write.access!=PipeAccess::writeOnly ||
        read.device!=write.device || read.inode!=write.inode) return PairObservation::rejected;
    return PairObservation::consistent; // Not proof of anonymity, sole child recipient, or no dup.
}

} // namespace voxgleam::recommend::loopback::rendezvous
