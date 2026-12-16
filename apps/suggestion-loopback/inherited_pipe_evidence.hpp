#pragma once
// Descriptor-validation only. These probes do not create pipes, read, write,
// close, duplicate, set inherit flags or authenticate the holder's process.
#include <cstdint>

namespace voxgleam::recommend::loopback::rendezvous {

using OpaqueDescriptor=std::uintptr_t; // Native HANDLE bits on Windows, fd on POSIX.
enum class PipeAccess { unavailable, readOnly, writeOnly };
enum class PairObservation { rejected, unavailable, consistent };

struct DescriptorObservation {
    bool bytePipe{};
    bool nonInheritable{};
    PipeAccess access{};
    bool knownNonblocking{};
    std::uintmax_t device{},inode{}; // Supplemental POSIX facts, never pipe provenance.
};

// Use on the live descriptor held by the trusted launcher/child. These facts
// are not enough to populate a portable PipeWitness's launch assertions.
[[nodiscard]] DescriptorObservation observeExistingPipe(OpaqueDescriptor descriptor) noexcept;

// Supplemental pre-launch observation for the original, sealed endpoints.
// Windows does not provide these pair/access facts via this probe, so do not
// infer the same pair from HANDLE numbers or type flags.
[[nodiscard]] PairObservation observeOriginalPair(OpaqueDescriptor reader,
                                                   OpaqueDescriptor writer) noexcept;

} // namespace voxgleam::recommend::loopback::rendezvous
