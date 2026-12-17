#pragma once

#include "core/recording/native_capture_destination.hpp"

#if defined(__APPLE__) || (defined(__linux__) && defined(SYS_renameat2))
namespace desktop::mac_capture_app {

// Opt-in helper. Pin on the trusted native chooser completion, not from a
// settings path or on a later Record click. Host holds and retires this grant.
namespace Cap=voxgleam::recording::native_capture_destination::detail;
class ReviewedCaptureFolder final {
public:
    ReviewedCaptureFolder(const ReviewedCaptureFolder&)=delete;
    ReviewedCaptureFolder& operator=(const ReviewedCaptureFolder&)=delete;
    ReviewedCaptureFolder(ReviewedCaptureFolder&&)=default;
    ReviewedCaptureFolder& operator=(ReviewedCaptureFolder&&)=delete;

    using Path=std::filesystem::path;
    [[nodiscard]] static std::optional<ReviewedCaptureFolder> pin(
            const Path& chosen,std::uint64_t chooserRevision,bool explicitlyChosen) noexcept try {
        if(!explicitlyChosen || !chooserRevision) return {};
        auto fd=openFromRoot(chosen);
        struct stat identity{};
        if(!fd || !Cap::privateDirectory(fd.get(),identity)) return {};
        return ReviewedCaptureFolder(chosen,chooserRevision,identity,std::move(fd));
    } catch(...) { return {}; }

    // Borrow for one synchronous call to the recording sink, which duplicates
    // it and rechecks the exact destination itself. No remembered path can
    // create a different descriptor or make an expired revision valid.
    [[nodiscard]] std::optional<int> borrow(
            const Path& sameChosen,std::uint64_t chooserRevision) const noexcept try {
        if(!held_ || chooserRevision!=revision_ || sameChosen!=chosen_) return {};
        auto named=openFromRoot(chosen_);
        struct stat a{},b{};
        if(!named || !Cap::privateDirectory(held_.get(),a) ||
           !Cap::privateDirectory(named.get(),b) || !Cap::same(a,identity_) ||
           !Cap::same(a,b)) return {};
        return held_.get();
    } catch(...) { return {}; }

private:
    ReviewedCaptureFolder(Path chosen,std::uint64_t revision,struct stat identity,Cap::Fd held)
        : chosen_(std::move(chosen)),revision_(revision),identity_(identity),held_(std::move(held)) {}
    static Cap::Fd openFromRoot(const Path& path) {
        if(!path.is_absolute() || path==path.root_path() || path!=path.lexically_normal())
            return Cap::Fd{};
        constexpr auto flags=O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC;
        Cap::Fd held(::open("/",flags));
        for(const auto& step:path.relative_path()) {
            if(step.empty() || step=="." || step==".." || !held) return Cap::Fd{};
            held.reset(::openat(held.get(),step.c_str(),flags));
        }
        return held;
    }
    Path chosen_;
    std::uint64_t revision_;
    struct stat identity_;
    Cap::Fd held_;
};
}
#endif
