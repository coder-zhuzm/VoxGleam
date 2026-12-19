#pragma once
#include "core/use_case/backing_wav.hpp"
#include <cstdint>
#include <filesystem>
#include <optional>
#include <stop_token>
#include <utility>
#include <vector>

namespace voxgleam::app::native_backing_choice {
namespace fs=std::filesystem;
namespace wav=backing_wav;

struct PickerApproval {
    wav::Selection selection;
    fs::path exactPath;
    friend bool operator==(const PickerApproval&,const PickerApproval&)=default;
};
enum class Status { opened, cancelled, stale, unsafe, unavailable };
struct PhysicalFile {
    std::uint64_t volume{}, inode{};
    friend bool operator==(const PhysicalFile&,const PhysicalFile&)=default;
};

#if (defined(__linux__) && defined(O_PATH)) || \
    (defined(__APPLE__) && defined(O_NOFOLLOW_ANY) && defined(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES) && \
     defined(IOPOL_MATERIALIZE_DATALESS_FILES_OFF) && defined(SF_DATALESS))
inline constexpr bool supported=wav::nativeSelectionSupported;
namespace local=suggestion_file::detail;
struct Result {
    Status status{Status::unavailable};
    std::optional<wav::SelectedFile> file;
    std::optional<PhysicalFile> identity;
};

namespace detail {

[[nodiscard]] inline bool eligiblePath(const fs::path& path) {
    const auto& original=path.native();
    if(!path.is_absolute() || original!=path.lexically_normal().native() ||
       original.starts_with("//") || original.find('\0')!=std::string::npos ||
       !path.has_filename() || path.stem().empty()) return false;
    unsigned components{};
    for(const auto& component:path.relative_path()) {
        const auto& leaf=component.native();
        if(++components>64 || leaf.empty() || leaf=="." || leaf==".." ||
           leaf.find_first_of(":\\")!=std::string::npos) return false;
    }
    auto suffix=path.extension().native();
    for(auto& ch:suffix) if(ch>='A' && ch<='Z') ch=static_cast<char>(ch-'A'+'a');
    return components && suffix==".wav";
}
struct Dir {
    local::Descriptor fd;
    fs::path fromParent;
};
#if defined(__linux__)
constexpr int directoryFlags=O_PATH|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC;
constexpr int dataFlags=O_RDONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK|O_NOCTTY;
#ifdef AT_NO_AUTOMOUNT
constexpr int namedFlags=AT_SYMLINK_NOFOLLOW|AT_NO_AUTOMOUNT;
#else
constexpr int namedFlags=AT_SYMLINK_NOFOLLOW;
#endif
#else
constexpr int directoryFlags=O_RDONLY|O_DIRECTORY|O_NOFOLLOW_ANY|O_CLOEXEC|O_NONBLOCK;
constexpr int dataFlags=O_RDONLY|O_NOFOLLOW_ANY|O_CLOEXEC|O_NONBLOCK|O_NOCTTY;
constexpr int namedFlags=AT_SYMLINK_NOFOLLOW;
#endif

[[nodiscard]] inline bool sameDirectory(const struct stat& a,const struct stat& b) noexcept {
    return S_ISDIR(a.st_mode) && S_ISDIR(b.st_mode) && a.st_dev==b.st_dev && a.st_ino==b.st_ino;
}
[[nodiscard]] inline bool stillNamed(const std::vector<Dir>& chain) noexcept {
    for(std::size_t i=1;i<chain.size();++i) {
        struct stat pinned{}, relative{};
        if(::fstat(chain[i].fd.get(),&pinned)!=0 ||
           ::fstatat(chain[i-1].fd.get(),chain[i].fromParent.c_str(),&relative,namedFlags)!=0 ||
           !sameDirectory(pinned,relative)) return false;
    }
    return !chain.empty();
}

}

// A one-use grant minted only by the dedicated backing picker completion,
// not from a stored path or an unsolicited file association. The serialized
// host owns the non-reused chooser generation and mints at most one accepted
// grant for its click. Even a cancelled/failed attempt consumes that grant.
// open consumes it on a local non-RT worker and never reads waveform bytes.
class Choice final {
public:
    Choice(Choice&& other) noexcept : approval_(std::exchange(other.approval_,{})) {}
    Choice(const Choice&)=delete;
    Choice& operator=(const Choice&)=delete;

    [[nodiscard]] static std::optional<Choice> accept(PickerApproval approval,bool explicitBackingPicker) noexcept try {
        if(!explicitBackingPicker || !approval.selection.valid() || !detail::eligiblePath(approval.exactPath)) return {};
        return Choice(std::move(approval));
    } catch(...) {return {};}

    // Observe returns the actually current PickerApproval, including the
    // exact path of the dedicated completion. It must not echo this request.
    // Return a pinned SelectedFile directly (duplicates exact native handles),
    // plus its native object identity for a later host comparison. Do not
    // reopen the selection by name. The importer validates real RIFF/PCM.
    template<class Observe>
    [[nodiscard]] Result open(Observe&& observe,std::stop_token stop={}) && noexcept try {
        auto approval=std::exchange(approval_,{});
        const auto failed=[](Status status) noexcept {return Result{status,{},{}};};
        if(!approval) return failed(Status::stale);
        if(stop.stop_requested()) return failed(Status::cancelled);
        const auto fresh=[&] {return observe()==*approval;};
        if(!fresh()) return failed(Status::stale);
        if(stop.stop_requested()) return failed(Status::cancelled);
        const auto& path=approval->exactPath;
#if defined(__APPLE__)
        const local::NoMaterialize noHydration;
        if(!noHydration.ready || !local::localMountTable(path.native())) return failed(Status::unsafe);
#endif
        std::vector<detail::Dir> chain;
        local::Descriptor root(::open("/",detail::directoryFlags));
        if(!root || !local::localVolume(root.get())) return failed(Status::unsafe);
        chain.push_back({std::move(root),{}});
        for(const auto& part:path.parent_path().relative_path()) {
            if(stop.stop_requested()) return failed(Status::cancelled);
            local::Descriptor next(::openat(chain.back().fd.get(),part.c_str(),detail::directoryFlags));
            if(!next || !local::localVolume(next.get())) return failed(Status::unsafe);
            chain.push_back({std::move(next),part});
        }
        const auto parent=chain.back().fd.get();
        const auto leaf=path.filename();
        struct stat initial{};
        if(!detail::stillNamed(chain) ||
           ::fstatat(parent,leaf.c_str(),&initial,detail::namedFlags)!=0 ||
           !local::eligibleEntry(initial) || !initial.st_ino) return failed(Status::unsafe);
#if defined(__linux__)
        // Metadata-only O_PATH proof refuses a foreign mount before opening
        // any file data. There is one subsequent read-only data open, not
        // a second decoder/path reopen after validation.
        const local::Descriptor proof(::openat(parent,leaf.c_str(),O_PATH|O_NOFOLLOW|O_CLOEXEC));
        struct stat observed{};
        if(!proof || !local::localVolume(proof.get()) || ::fstat(proof.get(),&observed)!=0 ||
           !local::sameFile(initial,observed)) return failed(Status::unsafe);
#endif
        const auto originalStillNamed=[&] {
            struct stat named{};
            return detail::stillNamed(chain) && ::fstatat(parent,leaf.c_str(),&named,detail::namedFlags)==0 &&
                   local::sameFile(initial,named);
        };
        if(!fresh() || !originalStillNamed()) return failed(Status::stale);
        if(stop.stop_requested()) return failed(Status::cancelled);
        const local::Descriptor data(::openat(parent,leaf.c_str(),detail::dataFlags));
        if(!data) return failed(originalStillNamed()?Status::unsafe:Status::stale);
        const auto heldStillOriginal=[&] {
            struct stat held{};
            return ::fstat(data.get(),&held)==0 && local::sameFile(initial,held) &&
                   local::localVolume(data.get()) && originalStillNamed();
        };
        if(!heldStillOriginal()) return failed(Status::stale);
        auto selected=wav::SelectedFile::pin(approval->selection,true,parent,data.get(),leaf);
        if(!selected) return failed(heldStillOriginal()?Status::unsafe:Status::stale);
        if(!fresh() || !heldStillOriginal() || !selected->unchanged()) return failed(Status::stale);
        if(stop.stop_requested()) return failed(Status::cancelled);
        return {Status::opened,std::move(selected),PhysicalFile{static_cast<std::uint64_t>(initial.st_dev),
                                                                static_cast<std::uint64_t>(initial.st_ino)}};
    } catch(...) {return {Status::unavailable,{},{}};}
private:
    explicit Choice(PickerApproval approved) noexcept : approval_(std::move(approved)) {}
    std::optional<PickerApproval> approval_;
};
#else
// No implicit path-reader fallback on platforms without this native policy.
inline constexpr bool supported=false;
#endif
}
