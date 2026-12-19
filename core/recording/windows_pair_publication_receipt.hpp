// SPDX-License-Identifier: MIT
#pragma once
#include <cstdint>

namespace voxgleam::recording::windows_printed_vocal_destination {class Writer;}
namespace voxgleam::recording::windows_pair_publication {
enum class Outcome { unobserved, confirmedNoRename, admittedUnverified, verifiedPair };
struct Receipt {
    Outcome outcome{Outcome::unobserved};
    std::uint64_t frames{}; // nonzero only after exact final paired readback
};

// One native writer, one witness, serialized worker access. This contains
// no path, file handle, grant or capture-drain proof. Copy only the Receipt
// to another thread after that worker has positively settled the command.
class Witness final {
public:
    Witness() noexcept=default;
    Witness(const Witness&)=delete;
    Witness& operator=(const Witness&)=delete;
    [[nodiscard]] Receipt read() const noexcept {return result_;}
private:
    friend class windows_printed_vocal_destination::Writer;
    bool claimed_{};
    Receipt result_;
};
} // namespace voxgleam::recording::windows_pair_publication
