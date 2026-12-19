// SPDX-License-Identifier: MIT
#pragma once
#include "core/recording/native_paired_take_catalog.hpp"
#include "core/recording/stem_take.hpp"
#include <atomic>
#include <cstring>
#include <memory>
#if defined(__linux__)
#include <linux/stat.h>
#endif

namespace voxgleam::recording::native_paired_take_reader {
namespace g=paired_take_receipt_gate;
namespace r=paired_take_receipt;
namespace nc=native_paired_take_catalog;
#if (defined(__linux__) && defined(SYS_renameat2) && defined(O_PATH)) || \
    (defined(__APPLE__) && defined(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES) && \
     defined(IOPOL_MATERIALIZE_DATALESS_FILES_OFF) && defined(SF_DATALESS) && defined(O_NOFOLLOW_ANY))
inline constexpr bool supported=nc::supported;
namespace fd=native_capture_destination::detail;

// The native owner provides the exact authorized user-selected group and the
// independently observed stable volume UUID for that same FD. Never get it
// from a receipt, catalog row, guessed location or transient device number.
// The caller keeps the borrowed group descriptor through this call.
struct Choice {
    g::Scope scope;
    g::Id handoff{};
    int exactDirectory{-1};
    r::Key independentlyObservedVolume{};
    bool explicitComplete{};
};
namespace detail {
constexpr std::array<const char*,3> names{"pair.receipt","raw.wav","wet.wav"};
constexpr std::size_t blockBytes=64*1024;
struct Node {
    fd::Fd handle;
    struct stat stat{};
};
struct Held {
    fd::Fd group;
    struct stat groupStat{};
    std::array<Node,3> files;
    r::UntrustedClaim claim;
    g::Selection selected;
    [[nodiscard]] bool current() const noexcept {
        struct stat groupNow{};
        if(!group || !fd::privateDirectory(group.get(),groupNow) || !fd::same(groupStat,groupNow)) return false;
        for(std::size_t i=0;i<files.size();++i) {
            const auto& x=files[i];
            struct stat now{};
            if(!x.handle || !nc::detail::observed(x.handle.get(),now,groupStat.st_dev,
                                     static_cast<std::size_t>(x.stat.st_size)) ||
               !fd::sameWrittenFile(x.stat,now) || !nc::detail::exactName(group.get(),names[i],now))
                return false;
        }
        return true;
    }
};
[[nodiscard]] inline r::Key key(std::uint64_t hi,std::uint64_t lo) noexcept {
    r::Key out{};
    for(unsigned j=0;j<8;++j) {
        out[j]=static_cast<std::uint8_t>(hi>>(8*j));out[j+8]=static_cast<std::uint8_t>(lo>>(8*j));
    }
    return out;
}
[[nodiscard]] inline std::optional<g::Object> identify(int handle,const struct stat& pinned,
                                                     const r::Key& volume) noexcept {
    if(!pinned.st_ino || !r::detail::nonzero(volume)) return {};
#if defined(__APPLE__)
    const auto seconds=pinned.st_birthtimespec.tv_sec;
    const auto nanos=pinned.st_birthtimespec.tv_nsec;
#else
    struct statx x{};
    if(::statx(handle,"",AT_EMPTY_PATH|AT_NO_AUTOMOUNT,STATX_INO|STATX_BTIME,&x)!=0 ||
       (x.stx_mask&(STATX_INO|STATX_BTIME))!=(STATX_INO|STATX_BTIME) ||
       x.stx_ino!=static_cast<std::uint64_t>(pinned.st_ino)) return {};
    const auto seconds=x.stx_btime.tv_sec;
    const auto nanos=x.stx_btime.tv_nsec;
#endif
    struct stat again{};
    if(seconds<=0 || std::uint64_t(nanos)>=1'000'000'000ull || ::fstat(handle,&again)!=0 ||
        !fd::sameWrittenFile(pinned,again)) return {};
    return g::Object{volume,key(pinned.st_ino,0),key(seconds,nanos)};
}
[[nodiscard]] inline bool pinKnown(Held& hold,std::size_t index,std::size_t expected) noexcept {
    auto& file=hold.files[index];
    const auto name=names[index];
    struct stat before{};
    if(::fstatat(hold.group.get(),name,&before,AT_SYMLINK_NOFOLLOW)!=0 ||
       !nc::detail::rawEntry(before,hold.groupStat.st_dev,expected)) return false;
#if defined(__linux__)
    const fd::Fd at(::openat(hold.group.get(),name,O_PATH|O_NOFOLLOW|O_CLOEXEC));
    struct stat pinned{};
    if(!at || !fd::local(at.get()) || ::fstat(at.get(),&pinned)!=0 ||
       !fd::sameWrittenFile(before,pinned)) return false;
#endif
    file.handle.reset(::openat(hold.group.get(),name,nc::detail::openFlags));
    const int flags=file.handle?::fcntl(file.handle.get(),F_GETFL):-1;
    return flags>=0 && (flags&O_ACCMODE)==O_RDONLY &&
        nc::detail::observed(file.handle.get(),file.stat,hold.groupStat.st_dev,expected) &&
        fd::sameWrittenFile(before,file.stat) && nc::detail::exactName(hold.group.get(),name,file.stat);
}

template<class Current>
[[nodiscard]] bool active(const g::Selection& chosen,Current& current,std::stop_token stop) {
    return !stop.stop_requested() && std::invoke(current,chosen.scope,chosen.handoff) && !stop.stop_requested();
}
template<class Active>
[[nodiscard]] bool readPart(int handle,std::uint64_t offset,std::span<char> out,Active& active) {
    while(!out.empty()) {
        if(!active()) return false;
        const auto got=::pread(handle,out.data(),out.size(),static_cast<off_t>(offset));
        if(got<0 && errno==EINTR) continue;
        if(got<=0) return false;
        offset+=static_cast<std::uint64_t>(got);
        out=out.subspan(static_cast<std::size_t>(got));
    }
    return true;
}
template<class Active>
[[nodiscard]] std::optional<g::Lane> measure(const Node& file,unsigned channels,
                                            const r::Fields& expected,Active& current) {
    const auto n=expected.frames*3u*channels;
    const auto header=pcm24::header(expected.rate,channels,static_cast<std::uint32_t>(n));
    const auto& claimedDigest=channels==1?expected.rawPcm:expected.wetPcm;
    std::array<char,44> got{};
    if(!readPart(file.handle.get(),0,got,current) || got!=header) return {};
    recovery::Sha256 sha;
    std::array<char,blockBytes> block{};
    for(std::uint64_t at=0;at<n;) {
        auto part=std::span<char>(block).first(static_cast<std::size_t>(std::min<std::uint64_t>(n-at,block.size())));
        if(!readPart(file.handle.get(),44+at,part,current)) return {};
        sha.update(part);
        at+=part.size();
    }
    if(n&1) {
        char pad{};
        if(!readPart(file.handle.get(),44+n,{&pad,1},current) || pad!=0) return {};
    }
    const auto measured=r::decodeWriterDigest(sha.digest());
    if(!current() || !measured || *measured!=claimedDigest) return {};
    return g::Lane{expected.rate,expected.frames,*measured,channels};
}

template<class Current>
[[nodiscard]] std::optional<g::Observed> observe(const std::shared_ptr<const Held>& held,
        const nc::Store& catalog,const g::Scope& scope,g::Id handoff,g::Id observation,
        Current& current,std::stop_token stop) {
#if defined(__APPLE__)
    const voxgleam::app::suggestion_file::detail::NoMaterialize noHydration;
    if(!noHydration.ready) return {};
#endif
    if(!held || scope!=held->selected.scope || handoff!=held->selected.handoff ||
       !active(held->selected,current,stop) || !held->current()) return {};
    const auto registration=nc::catalog::findAfterChoice(scope,held->claim.fields.take,held->selected,observation,
        [&](nc::catalog::Address id){return catalog.find(id);});
    if(!registration || !active(held->selected,current,stop) || !held->current()) return {};
    return g::Observed{scope,registration,held->selected};
}
} // namespace detail

inline constexpr std::size_t maxWetReadFrames=8192;
enum class WetRead { read, invalidRange, cancelled, stale, io };

// Off-UI/RT worker only: local registered catalog lookup may fsync directory
// metadata. Adopt exact metadata before a separately invoked, bounded Wet
// read. No paths or native handles escape; never opens a device or starts
// playback. The caller retains the same trusted Store and real scope through
// every job and rechecks its own playback/handoff before delivering samples.
class Prepared final {
public:
    Prepared(Prepared&&)=default;
    Prepared(const Prepared&)=delete;
    Prepared& operator=(const Prepared&)=delete;
    [[nodiscard]] g::Selection selection() const noexcept {return held_?held_->selected:g::Selection{};}
    [[nodiscard]] r::Key take() const noexcept {return held_?held_->claim.fields.take:r::Key{};}

    template<class Current>
    [[nodiscard]] std::optional<g::Observed> reobserve(const nc::Store& catalog,const g::Scope& scope,
          g::Id handoff,g::Id observation,Current&& current,std::stop_token stop={}) const noexcept try {
        const auto retain=held_; // scope callback may retire the original owner
        return detail::observe(retain,catalog,scope,handoff,observation,current,stop);
    } catch(...) {return {};}

    template<class Current,class Install>
    [[nodiscard]] g::Status adopt(const nc::Store& catalog,const g::Scope& scope,
          g::Id handoff,g::Id observation,Current&& current,Install&& install,
          std::stop_token stop={}) noexcept try {
        const auto retain=held_;
        const auto approval=approval_; // install callback may retire the original owner
        auto gate=std::move(gate_);
        const auto outcome=std::move(gate).finish(proof_,[&]{
            return detail::observe(retain,catalog,scope,handoff,observation,current,stop).value_or(g::Observed{});
        },std::forward<Install>(install),stop);
        if(outcome==g::Status::approved && approval) {
            approval->catalog.store(&catalog,std::memory_order_relaxed);
            approval->observation.store(observation,std::memory_order_release);
        }
        return outcome;
    } catch(...) {return g::Status::interrupted;}

    // Worker-only exact packed interleaved L/R s24LE. Offset is relative to
    // the original take, not its native firstFrame or timeline placement.
    // Non-success never exposes partial/stale bytes in the caller buffer.
    // No whole-duration allocation or reread of the RAW lane. Authorization
    // and stable native objects are checked around reads; initial adoption
    // verified both complete checksums. Same-UID malicious mutation remains
    // outside the native private storage model.
    template<class Current>
    [[nodiscard]] WetRead readWetRange(std::uint64_t sourceBegin,std::span<std::uint8_t> packed,
          const nc::Store& catalog,const g::Scope& scope,g::Id handoff,g::Id observation,
          Current&& current,std::stop_token stop={}) const noexcept try {
        constexpr std::uint64_t stride=6, header=44;
        if(packed.empty() || packed.size()%stride || packed.size()/stride>maxWetReadFrames)
            return WetRead::invalidRange;
        if(stop.stop_requested()) return WetRead::cancelled;
        const auto retain=held_;
        const auto approval=approval_;
        if(!retain || !approval || !observation ||
           approval->observation.load(std::memory_order_acquire)!=observation ||
           approval->catalog.load(std::memory_order_relaxed)!=&catalog ||
           scope!=retain->selected.scope || handoff!=retain->selected.handoff) return WetRead::stale;
        const auto count=static_cast<std::uint64_t>(packed.size()/stride);
        const auto available=retain->claim.fields.frames;
        if(sourceBegin>=available || count>available-sourceBegin ||
           sourceBegin>(static_cast<std::uint64_t>(std::numeric_limits<off_t>::max())-header)/stride)
            return WetRead::invalidRange;
        const auto offset=header+stride*sourceBegin;
        if(packed.size()>static_cast<std::uint64_t>(std::numeric_limits<off_t>::max())-offset)
            return WetRead::invalidRange;
#if defined(__APPLE__)
        const voxgleam::app::suggestion_file::detail::NoMaterialize noHydration;
        if(!noHydration.ready) return WetRead::io;
#endif
        const auto fresh=[&] {
            const auto seen=detail::observe(retain,catalog,scope,handoff,observation,current,stop);
            return seen && seen->registration && seen->registration->sealed==retain->claim.fields &&
                seen->registration->objects==retain->selected.objects;
        };
        const auto invalid=[&]{return stop.stop_requested()?WetRead::cancelled:WetRead::stale;};
        if(!fresh()) return invalid();
        bool still=true;
        const auto active=[&]{return still=still && detail::active(retain->selected,current,stop);};
        std::array<char,maxWetReadFrames*stride> scratch;
        if(!detail::readPart(retain->files[2].handle.get(),offset,
                             std::span<char>(scratch).first(packed.size()),active)) {
            if(!still || !fresh()) return invalid();
            return WetRead::io;
        }
        if(!fresh()) return invalid();
        if(stop.stop_requested()) return WetRead::cancelled;
        std::memcpy(packed.data(),scratch.data(),packed.size());
        return WetRead::read;
    } catch(...) {return WetRead::io;}

    template<class Current>
    [[nodiscard]] static std::optional<Prepared> verify(Choice chosen,const nc::Store& catalog,
            g::Id observation,Current&& current,std::stop_token stop={}) noexcept try {
        if(!chosen.explicitComplete || !chosen.handoff || !chosen.scope.owner || !chosen.scope.chooser ||
           !chosen.scope.catalog || !r::detail::nonzero(chosen.scope.project) ||
           !r::detail::nonzero(chosen.independentlyObservedVolume) || stop.stop_requested()) return {};
#if defined(__APPLE__)
        const voxgleam::app::suggestion_file::detail::NoMaterialize noHydration;
        if(!noHydration.ready) return {};
#endif
        auto p=std::make_shared<detail::Held>();
        p->selected={chosen.scope,{},chosen.handoff,true,true,true};
        const auto active=[&]{return detail::active(p->selected,current,stop);};
        if(!active()) return {};
        p->group.reset(::fcntl(chosen.exactDirectory,F_DUPFD_CLOEXEC,3));
        if(!p->group || !fd::privateDirectory(p->group.get(),p->groupStat) ||
           !active() || !detail::pinKnown(*p,0,r::encodedBytes) || !active()) return {};
        r::Encoded bytes{};
        if(!nc::detail::readExact(p->files[0].handle.get(),bytes) || !active() ||
           !nc::detail::exactName(p->group.get(),detail::names[0],p->files[0].stat)) return {};
        const auto parsed=r::parse(bytes);
        if(!parsed.claim || parsed.claim->fields.project!=chosen.scope.project) return {};
        p->claim=*parsed.claim;
        const auto frames=p->claim.fields.frames;
        for(unsigned channels=1;channels<=2;++channels) {
            const auto size=frames*3u*channels;
            const auto complete=44+size+(size&1);
            if(complete>std::numeric_limits<std::size_t>::max() ||
               complete>static_cast<std::uint64_t>(std::numeric_limits<off_t>::max()) ||
               !active() || !detail::pinKnown(*p,channels,static_cast<std::size_t>(complete))) return {};
        }
        const auto volume=chosen.independentlyObservedVolume;
        const auto group=detail::identify(p->group.get(),p->groupStat,volume);
        const auto raw=detail::identify(p->files[1].handle.get(),p->files[1].stat,volume);
        const auto wet=detail::identify(p->files[2].handle.get(),p->files[2].stat,volume);
        if(!group || !raw || !wet) return {};
        p->selected.objects={*group,*raw,*wet};
        // Independent exact authority before any media bytes are read.
        const auto observed=detail::observe(p,catalog,chosen.scope,chosen.handoff,observation,current,stop);
        if(!observed) return {};
        auto gate=g::Gate::begin(p->claim,chosen.scope,*observed);
        if(!gate || !active()) return {};
        const auto readScope=gate->selected();
        if(!readScope) return {};
        const auto checkedRaw=detail::measure(p->files[1],1,observed->registration->sealed,active);
        if(!checkedRaw || !p->current() || !active()) return {};
        const auto checkedWet=detail::measure(p->files[2],2,observed->registration->sealed,active);
        if(!checkedWet || !p->current() || !active()) return {};
        return Prepared(std::move(p),std::move(*gate),g::Verified{*readScope,*checkedRaw,*checkedWet});
    } catch(...) {return {};}
private:
    struct Approval {
        std::atomic<const nc::Store*> catalog{};
        std::atomic<g::Id> observation{};
    };
    Prepared(std::shared_ptr<const detail::Held> hold,g::Gate gate,g::Verified proof)
       :held_(std::move(hold)),gate_(std::move(gate)),proof_(proof),approval_(std::make_shared<Approval>()){}
    std::shared_ptr<const detail::Held> held_;
    g::Gate gate_;
    g::Verified proof_;
    std::shared_ptr<Approval> approval_;
};
template<class Current>
[[nodiscard]] std::optional<Prepared> verifyChosen(Choice chosen,const nc::Store& catalog,
        g::Id observation,Current&& current,std::stop_token stop={}) noexcept {
    return Prepared::verify(chosen,catalog,observation,std::forward<Current>(current),stop);
}
#else
inline constexpr bool supported=false;
#endif
} // namespace voxgleam::recording::native_paired_take_reader
