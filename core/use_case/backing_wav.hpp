#pragma once
#include "core/use_case/vocal_mix.hpp"
#include "core/use_case/wav.hpp"
#include <cstdint>
#include <filesystem>
#include <optional>
#include <stop_token>
#include <utility>
#include <vector>

#if defined(__APPLE__) || defined(__linux__)
#include "core/use_case/suggestion_file.hpp" // existing bounded-local descriptor/identity checks, no JSON input here
#endif

namespace voxgleam::app::backing_wav {

enum class Role { unselected, backing, vocal, alreadyMixed };
struct Selection {
    std::uint64_t owner{}, chooserRevision{};
    Role role{Role::unselected};
    unsigned projectRate{};
    friend bool operator==(const Selection&,const Selection&)=default;
    [[nodiscard]] bool valid() const noexcept {
        return owner && chooserRevision && role==Role::backing && (projectRate==44100 || projectRate==48000);
    }
};
enum class Status { loaded, cancelled, stale, rateMismatch, tooLarge, invalidWav, unavailable };
struct Identity {
    Selection selection;
    std::uint64_t volume{}, inode{}, fileBytes{};
    std::int64_t modifiedSeconds{}, modifiedNanoseconds{}, changedSeconds{}, changedNanoseconds{};
    friend bool operator==(const Identity&,const Identity&)=default;
};

class Snapshot final {
public:
    Snapshot(Snapshot&&) noexcept=default;
    Snapshot& operator=(Snapshot&&) noexcept=default;
    Snapshot(const Snapshot&)=delete;
    Snapshot& operator=(const Snapshot&)=delete;
    [[nodiscard]] Identity identity() const noexcept { return identity_; }
    [[nodiscard]] unsigned rate() const noexcept { return rate_; }
    [[nodiscard]] unsigned channels() const noexcept { return right_.empty()?1u:2u; }
    [[nodiscard]] std::size_t frames() const noexcept { return left_.size(); }
    // Pure view of the chosen source with an explicit project placement.
    // Keep this owner alive. Original mono stays mono here; only Mix defines
    // how a mono backing contributes to both output channels.
    [[nodiscard]] vocal_mix::Backing at(std::uint64_t projectFrame) const & noexcept {
        return {{rate_,left_,right_},projectFrame};
    }
    vocal_mix::Backing at(std::uint64_t) const &&=delete;
private:
    friend class SelectedFile;
    Snapshot(Identity id,unsigned rate,std::vector<float> left,std::vector<float> right) noexcept
        :identity_(id),rate_(rate),left_(std::move(left)),right_(std::move(right)) {}
    Identity identity_;
    unsigned rate_{};
    std::vector<float> left_,right_;
};
struct Result { Status status{Status::unavailable}; std::optional<Snapshot> snapshot; };

#if defined(__linux__) || (defined(__APPLE__) && defined(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES) && \
    defined(IOPOL_MATERIALIZE_DATALESS_FILES_OFF) && defined(SF_DATALESS))
inline constexpr bool nativeSelectionSupported=true;
namespace local=suggestion_file::detail;

// POSIX chooser handoff only. The host must supply an already opened
// read-only descriptor of the exact freshly approved regular local file and
// its already verified parent, not open a remembered pathname for this call.
// On macOS opening the original host handle must not hydrate placeholders.
// Never opens/reopens a path or chooses any source. Role is explicit user
// intent; no inference about vocals or prior Mix content from a WAV signal.
class SelectedFile final {
    static constexpr std::uint64_t maxFileBytes=72ull*1024*1024;
    struct Changed {};
    struct IoError {};
public:
    SelectedFile(SelectedFile&&) noexcept=default;
    SelectedFile(const SelectedFile&)=delete;

    [[nodiscard]] static std::optional<SelectedFile> pin(Selection choice,bool explicitBackingPick,
            int selectedParent,int selectedFile,std::filesystem::path exactLeaf) noexcept try {
        const auto& leaf=exactLeaf.native();
        if(!explicitBackingPick || !choice.valid() || selectedParent<0 || selectedFile<0 ||
           leaf.empty() || exactLeaf!=exactLeaf.filename() ||
           leaf.find_first_of("/\\:")!=std::string::npos || leaf.find('\0')!=std::string::npos) return {};
        auto suffix=exactLeaf.extension().native();
        for(auto& c:suffix) if(c>='A' && c<='Z') c=static_cast<char>(c-'A'+'a');
        if(suffix!=".wav") return {};
        local::Descriptor parent(::fcntl(selectedParent,F_DUPFD_CLOEXEC,3));
        local::Descriptor file(::fcntl(selectedFile,F_DUPFD_CLOEXEC,3));
        if(!parent || !file || !local::localVolume(parent.get()) || !local::localVolume(file.get())) return {};
        const auto access=::fcntl(file.get(),F_GETFL);
        struct stat dir{}, initial{}, named{};
        if(access<0 || (access&O_ACCMODE)!=O_RDONLY ||
#if defined(__linux__) && defined(O_PATH)
           (access&O_PATH) ||
#endif
           ::fstat(parent.get(),&dir)!=0 || !S_ISDIR(dir.st_mode) ||
           ::fstat(file.get(),&initial)!=0 || !local::eligibleEntry(initial) || !initial.st_ino ||
           ::fstatat(parent.get(),exactLeaf.c_str(),&named,AT_SYMLINK_NOFOLLOW)!=0 ||
           !local::sameFile(initial,named)) return {};
        return SelectedFile(choice,std::move(parent),std::move(file),std::move(exactLeaf),initial);
    } catch(...) {return {};}

    [[nodiscard]] bool unchanged() const noexcept {
        struct stat opened{}, named{};
        return ::fstat(file_.get(),&opened)==0 && local::sameFile(initial_,opened) &&
               ::fstatat(parent_.get(),leaf_.c_str(),&named,AT_SYMLINK_NOFOLLOW)==0 &&
               local::sameFile(initial_,named);
    }

    // Worker only. Observe supplies a fresh live selection and can revoke
    // superseded operations. Do not call whilst an unsynchronized owner
    // can mutate selection state. The bytes are read from one native
    // read-only file only. Validate exact identity before/after reading
    // and never hand back partial, stale or mutable borrowed file data.
    template<class Observe>
    [[nodiscard]] Result load(const Selection& approved,Observe&& observe,std::stop_token stop={}) const noexcept try {
        if(stop.stop_requested()) return {Status::cancelled,{}};
#if defined(__APPLE__)
        const local::NoMaterialize noHydration;
        if(!noHydration.ready) return {Status::unavailable,{}};
#endif
        const auto fresh=[&] { return observe()==approved && unchanged(); };
        if(approved!=choice_ || !fresh()) return {Status::stale,{}};
        const auto size=static_cast<std::uint64_t>(initial_.st_size);
        if(size>maxFileBytes) return {Status::tooLarge,{}};
        const auto bytes=[&](std::uint64_t at,unsigned char* out,std::size_t count) {
            if(at>size || count>size-at) throw IoError{};
            while(count) {
                detail::checkpoint(stop);
                const auto what=::pread(file_.get(),out,count,static_cast<off_t>(at));
                if(what<0 && errno==EINTR) continue;
                if(what<=0) {
                    if(!unchanged()) throw Changed{};
                    throw IoError{};
                }
                const auto n=static_cast<std::size_t>(what);
                at+=n; out+=n; count-=n;
            }
        };
        const auto info=detail::inspectWavReader(SourceRevision{size},stop,bytes);
        if(!fresh()) return {Status::stale,{}};
        if(stop.stop_requested()) return {Status::cancelled,{}};
        if(info.sampleRate!=approved.projectRate) return {Status::rateMismatch,{}};
        if(info.totalFrames>std::uint64_t(info.sampleRate)*maxSelectionSeconds) return {Status::tooLarge,{}};
        const SampleRange full{0,info.totalFrames};
        auto left=detail::decodeWavReader(info,full,stop,0u,bytes).samples;
        auto right=info.channels==2?detail::decodeWavReader(info,full,stop,1u,bytes).samples:std::vector<float>{};
        if(!fresh()) return {Status::stale,{}};
        if(stop.stop_requested()) return {Status::cancelled,{}};
#if defined(__APPLE__)
        const auto modified=initial_.st_mtimespec,changed=initial_.st_ctimespec;
#else
        const auto modified=initial_.st_mtim,changed=initial_.st_ctim;
#endif
        return {Status::loaded,Snapshot({choice_,static_cast<std::uint64_t>(initial_.st_dev),
                    static_cast<std::uint64_t>(initial_.st_ino),size,
                    static_cast<std::int64_t>(modified.tv_sec),static_cast<std::int64_t>(modified.tv_nsec),
                    static_cast<std::int64_t>(changed.tv_sec),static_cast<std::int64_t>(changed.tv_nsec)},
                    info.sampleRate,std::move(left),std::move(right))};
    } catch(const detail::Cancelled&) { return {Status::cancelled,{}}; }
      catch(const Changed&) { return {Status::stale,{}}; }
      catch(const detail::Invalid&) { return {unchanged()?Status::invalidWav:Status::stale,{}}; }
      catch(...) { return {Status::unavailable,{}}; }
private:
    SelectedFile(Selection choice,local::Descriptor parent,local::Descriptor file,
                 std::filesystem::path leaf,struct stat initial) noexcept
        :choice_(choice),parent_(std::move(parent)),file_(std::move(file)),leaf_(std::move(leaf)),initial_(initial) {}
    Selection choice_;
    local::Descriptor parent_,file_;
    std::filesystem::path leaf_;
    struct stat initial_{};
};
#else
// Do not quietly substitute a path-based reader on an unverified platform.
inline constexpr bool nativeSelectionSupported=false;
#endif
}
