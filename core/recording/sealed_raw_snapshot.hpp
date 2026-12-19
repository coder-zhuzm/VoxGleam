#pragma once
// Explicit opt-in handoff. No default caller or pathname-based fallback.
#include "core/recording/native_capture_destination.hpp"
#include "core/recording/raw_input_take.hpp"
#include <string_view>
#include <vector>

#if defined(__APPLE__) || (defined(__linux__) && defined(SYS_renameat2))
namespace voxgleam::recording::completed_raw_handoff {
namespace at = native_capture_destination::detail;
namespace wav = app::detail;
using raw_input::Id;

struct Scope {
    Id owner{}, intent{}, lease{}, analysisContext{};
    bool operator==(const Scope&) const = default;
    [[nodiscard]] bool valid() const noexcept { return owner && intent && lease && analysisContext; }
};
// Supplied by the serialized host. A file path, UI status, or a timer cannot
// stand in for these generations and the positive retirement of the writer.
struct Current {
    Scope scope;
    bool inputAndWriterDrained{}, analysisCanAccept{};
};
class Snapshot final {
public:
    [[nodiscard]] std::span<const char> wavBytes() const noexcept { return bytes_; }
    [[nodiscard]] unsigned rate() const noexcept { return rate_; }
    [[nodiscard]] std::uint64_t frames() const noexcept { return frames_; }
private:
    friend class Seal;
    std::vector<char> bytes_;
    unsigned rate_{};
    std::uint64_t frames_{};
};

class Seal final {
public:
    Seal(const Seal&) = delete;
    Seal& operator=(const Seal&) = delete;
    Seal(Seal&&) noexcept = default;
    Seal& operator=(Seal&&) = delete;

    // Publisher inputs only: the exact runtime's positive closed receipt, held
    // take directory, and a read-only descriptor for the SAME writer-created
    // inode acquired before exposing it by name. Computing pcmSha from a later
    // open of raw.wav breaks this trust contract. Hash the actual PCM bytes
    // emitted by that writer (not the source floats, header, or odd pad byte).
    [[nodiscard]] static std::optional<Seal> pin(
            Scope scope, raw_input::Drain drain, const raw_input::Finished& done,
            unsigned rate, std::string_view pcmSha, int takeDirectory, int originalRaw) noexcept try {
        if (!scope.valid() || drain != raw_input::Drain::closedAndDrained || scope.lease != done.lease ||
            done.kind != raw_input::RecordingKind::rawOnly ||
            done.completion != raw_input::Phase::sealed || done.writer.status != TakeStatus::published ||
            !done.writer.frames || done.endFrame < done.firstFrame ||
            done.writer.frames != done.endFrame - done.firstFrame || (rate != 44100 && rate != 48000) ||
            done.writer.frames > std::uint64_t(rate) * app::maxSelectionSeconds ||
            pcmSha.size() != 64 || pcmSha.find_first_not_of("0123456789abcdef") != std::string_view::npos ||
            takeDirectory < 0 || originalRaw < 0) return {};
        const int flags = ::fcntl(originalRaw, F_GETFL);
        if (flags < 0 || (flags & O_ACCMODE) != O_RDONLY) return {};
        at::Fd directory(::fcntl(takeDirectory, F_DUPFD_CLOEXEC, 3));
        at::Fd file(::fcntl(originalRaw, F_DUPFD_CLOEXEC, 3));
        struct stat d{}, f{};
        const auto pcmBytes = 3 * done.writer.frames;
        if (!directory || !file || !at::privateDirectory(directory.get(), d) ||
            ::fstat(file.get(), &f) != 0 || !S_ISREG(f.st_mode) || f.st_dev != d.st_dev ||
            f.st_uid != ::geteuid() || !f.st_ino || f.st_nlink != 1 || (f.st_mode & 0022) != 0 ||
            !at::noExternalAcl(file.get()) || f.st_size != static_cast<off_t>(44 + pcmBytes + (pcmBytes & 1))) return {};
        Seal pinned(scope, rate, done.writer.frames, std::string(pcmSha),
                    std::move(directory), std::move(file), d, f);
        if (!pinned.stillNamed()) return {};
        return pinned;
    } catch (...) { return {}; }

    // Single owner / serialized callbacks only, including invalidation on a new
    // take, changing page, changing Analysis context, or abandoning handoff.
    // Work is bounded and belongs off audio/UI callbacks. The receiver must also
    // check the same generations before applying a worker reply.
    template<class Observe>
    [[nodiscard]] std::optional<Snapshot> snapshot(bool pressed, Observe&& observe,
                                                   std::stop_token stop = {}) noexcept try {
        if (!pressed || consumed_ || !file_) return {};
        consumed_ = true; // don't repeat a failed or stale attempt
        auto current = [&] {
            const Current s = observe();
            return s.scope == scope_ && s.inputAndWriterDrained && s.analysisCanAccept &&
                   !stop.stop_requested() && stillNamed();
        };
        if (!current()) return {};
        Snapshot out;
        out.bytes_.resize(static_cast<std::size_t>(identity_.st_size));
        out.rate_ = rate_;
        out.frames_ = frames_;
        constexpr std::size_t chunk = 64 * 1024;
        for (std::size_t offset = 0; offset < out.bytes_.size();) {
            if (stop.stop_requested()) return {};
            const auto count = std::min(chunk, out.bytes_.size() - offset);
            const auto countRead = ::pread(file_.get(), out.bytes_.data() + offset, count,
                                           static_cast<off_t>(offset));
            if (countRead < 0 && errno == EINTR) continue;
            if (countRead <= 0) return {};
            offset += static_cast<std::size_t>(countRead);
        }
        const auto* b = reinterpret_cast<const unsigned char*>(out.bytes_.data());
        const auto pcmBytes = static_cast<std::uint32_t>(3 * frames_);
        if (!wav::tag(b, "RIFF") || wav::u32(b + 4) != out.bytes_.size() - 8 ||
            !wav::tag(b + 8, "WAVEfmt ") || wav::u32(b + 16) != 16 ||
            wav::u16(b + 20) != 1 || wav::u16(b + 22) != 1 || wav::u32(b + 24) != rate_ ||
            wav::u32(b + 28) != rate_ * 3 || wav::u16(b + 32) != 3 || wav::u16(b + 34) != 24 ||
            !wav::tag(b + 36, "data") || wav::u32(b + 40) != pcmBytes ||
            ((pcmBytes & 1) && out.bytes_.back() != '\0')) return {};
        recovery::Sha256 sha;
        for (std::size_t offset = 0; offset < pcmBytes;) {
            if (stop.stop_requested()) return {};
            const auto count = std::min(chunk, pcmBytes - offset);
            sha.update({out.bytes_.data() + 44 + offset, count});
            offset += count;
        }
        if (sha.digest() != sha_ || !current()) return {};
        return out;
    } catch (...) { return {}; }

private:
    Seal(Scope scope, unsigned rate, std::uint64_t frames, std::string sha,
         at::Fd directory, at::Fd file, const struct stat& d, const struct stat& f) noexcept
        : scope_(scope), rate_(rate), frames_(frames), sha_(std::move(sha)),
          directory_(std::move(directory)), file_(std::move(file)), directoryIdentity_(d), identity_(f) {}
    [[nodiscard]] bool stillNamed() const noexcept {
        struct stat d{}, held{}, named{};
        return at::privateDirectory(directory_.get(), d) && at::same(d, directoryIdentity_) &&
               ::fstat(file_.get(), &held) == 0 && at::sameWrittenFile(held, identity_) &&
               ::fstatat(directory_.get(), "raw.wav", &named, AT_SYMLINK_NOFOLLOW) == 0 &&
               at::sameWrittenFile(named, identity_);
    }
    Scope scope_;
    unsigned rate_;
    std::uint64_t frames_;
    std::string sha_;
    at::Fd directory_, file_;
    struct stat directoryIdentity_, identity_;
    bool consumed_{};
};
}
#endif
