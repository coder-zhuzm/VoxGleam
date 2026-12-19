#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace voxgleam::timeline {
using Frame=std::uint64_t;
using Id=std::uint64_t;
inline constexpr auto maxFrame=std::numeric_limits<Frame>::max();
inline constexpr std::size_t maxClips=1024, maxSources=1024, maxUndo=32;

// This editor uses one integer native-rate timeline. Frame intervals are all
// half-open; source offsets are relative to that sealed take, not device time.
struct Range {
    Frame begin{},end{};
    [[nodiscard]] bool valid() const noexcept {return begin<end;}
    friend bool operator==(const Range&,const Range&)=default;
};
struct SourceStamp {
    // The host owns these non-reused identities and binds revision to the
    // entire verified RAW+Wet pair. A pathname, file size or current scene is
    // not a revision. Already-authenticated stamps only; no file access here.
    Id take{},revision{};
    unsigned rate{};
    Frame firstFrame{},frames{};
    friend bool operator==(const SourceStamp&,const SourceStamp&)=default;
};
struct Clip {
    Id id{};
    SourceStamp source;
    Range sourceRange;
    Frame timelineBegin{};
    friend bool operator==(const Clip&,const Clip&)=default;
};
struct Resolved {
    Id clip{};
    SourceStamp source;
    Range sourceRange,timelineRange;
};
struct SourcePoint {
    Id clip{};
    SourceStamp source;
    Frame relativeFrame{},absoluteFrame{};
};
enum class Status {
    ok, unchanged, staleRevision, unknownClip, invalidRange, invalidLayout,
    invalidCatalog, sourceUnavailable, rateMismatch, overlap, limit, nothingToUndo
};

namespace detail {
[[nodiscard]] inline bool knownRate(unsigned rate) noexcept {return rate==44100 || rate==48000;}
[[nodiscard]] inline bool validCatalog(std::span<const SourceStamp> live) noexcept {
    if(live.size()>maxSources) return false;
    Id prior{};
    for(const auto& s:live) {
        if(s.take<=prior || !s.revision || !knownRate(s.rate) || !s.frames || s.firstFrame>maxFrame-s.frames) return false;
        prior=s.take;
    }
    return true;
}
[[nodiscard]] inline Status checkClip(unsigned rate,const Clip& c,std::span<const SourceStamp> live) noexcept {
    if(!c.id) return Status::invalidLayout;
    const auto found=std::ranges::lower_bound(live,c.source.take,{},&SourceStamp::take);
    if(found==live.end() || *found!=c.source) return Status::sourceUnavailable;
    if(found->rate!=rate) return Status::rateMismatch;
    if(!c.sourceRange.valid() || c.sourceRange.end>found->frames ||
       c.timelineBegin>maxFrame-(c.sourceRange.end-c.sourceRange.begin)) return Status::invalidRange;
    return Status::ok;
}
// Call only after checkClip; no unchecked arithmetic on imported data.
[[nodiscard]] inline Range placement(const Clip& c) noexcept {
    return {c.timelineBegin,c.timelineBegin+(c.sourceRange.end-c.sourceRange.begin)};
}
}

// UI/worker control layer only. The catalog is a freshly observed snapshot
// of available immutable native takes, sorted by unique take ID. Unknown or
// replaced takes are omitted or have a different stamp. Never infer this
// catalog from clip requests or unchecked JSON/path text.
[[nodiscard]] inline Status validate(unsigned rate,std::span<const Clip> clips,
                                     std::span<const SourceStamp> live) noexcept {
    if(!detail::knownRate(rate)) return Status::rateMismatch;
    if(clips.size()>maxClips) return Status::limit;
    if(!detail::validCatalog(live)) return Status::invalidCatalog;
    std::array<Id,maxClips> ids;
    std::size_t i{};
    Frame priorEnd{};
    for(const auto& c:clips) {
        if(const auto s=detail::checkClip(rate,c,live);s!=Status::ok) return s;
        if(i && c.timelineBegin<priorEnd) return Status::overlap; // includes non-canonical ordering
        ids[i++]=c.id;
        priorEnd=detail::placement(c).end;
    }
    auto used=std::span(ids).first(i);
    std::ranges::sort(used);
    if(std::ranges::adjacent_find(used)!=used.end()) return Status::invalidLayout;
    return Status::ok;
}

// Logical edits of one lane of linked take segments, not a channel mixer.
// RAW stays mono; Wet stays stereo. No audio, path, project write, ripple,
// crossfade, resample, play or reopen. Gaps remain gaps. A stale gesture cannot
// edit a later revision. The caller must keep the exact immutable source
// certificate/bytes alive while consuming a result; these are value mappings.
class Editor final {
public:
    Editor(Editor&&) noexcept=default;
    Editor& operator=(Editor&&) noexcept=default;
    Editor(const Editor&)=delete;
    Editor& operator=(const Editor&)=delete;

    [[nodiscard]] static std::optional<Editor> create(unsigned rate,std::span<const Clip> initial,
            std::span<const SourceStamp> catalog) noexcept try {
        if(validate(rate,initial,catalog)!=Status::ok) return {};
        return Editor(rate,initial);
    } catch(...) {return {};}
    [[nodiscard]] unsigned rate() const noexcept {return rate_;}
    [[nodiscard]] Id revision() const noexcept {return revision_;}
    [[nodiscard]] std::size_t undoDepth() const noexcept {return history_.size();}
    // Borrowed, invalidated by a successful edit or move; keep a value copy
    // for durable or off-thread use. These edits do not define a file schema.
    [[nodiscard]] std::span<const Clip> clips() const noexcept {return clips_;}

    [[nodiscard]] std::optional<Resolved> resolve(Id id,std::span<const SourceStamp> current) const noexcept {
        const auto c=std::ranges::find(clips_,id,&Clip::id);
        if(c==clips_.end() || !detail::validCatalog(current) ||
           detail::checkClip(rate_,*c,current)!=Status::ok) return {};
        return Resolved{c->id,c->source,c->sourceRange,detail::placement(*c)};
    }
    [[nodiscard]] std::optional<SourcePoint> locate(Frame at,std::span<const SourceStamp> current) const noexcept {
        const auto after=std::ranges::upper_bound(clips_,at,{},&Clip::timelineBegin);
        if(after==clips_.begin()) return {};
        const auto& c=*(after-1);
        if(at>=detail::placement(c).end || !detail::validCatalog(current) ||
           detail::checkClip(rate_,c,current)!=Status::ok) return {};
        const auto relative=c.sourceRange.begin+(at-c.timelineBegin);
        return SourcePoint{c.id,c.source,relative,c.source.firstFrame+relative};
    }

    // The left piece keeps its ID, the right uses a fresh ID, never recycled
    // after Undo. Frame at the split belongs to the right.
    [[nodiscard]] Status split(Id seen,Id id,Frame at,std::span<const SourceStamp> current) noexcept try {
        if(const auto s=preflight(seen,current);s!=Status::ok) return s;
        const auto found=std::ranges::find(clips_,id,&Clip::id);
        if(found==clips_.end()) return Status::unknownClip;
        const auto place=detail::placement(*found);
        if(at<=place.begin || at>=place.end) return Status::invalidRange;
        if(clips_.size()>=maxClips || highestClip_==std::numeric_limits<Id>::max()) return Status::limit;
        const auto cut=found->sourceRange.begin+(at-place.begin);
        auto draft=clips_;
        auto left=draft.begin()+(found-clips_.begin());
        auto right=*left;
        left->sourceRange.end=cut;
        right.id=highestClip_+1;right.sourceRange.begin=cut;right.timelineBegin=at;
        draft.insert(left+1,right);
        commit(std::move(draft));
        ++highestClip_;
        return Status::ok;
    } catch(...) {return Status::limit;}

    // The caller marks a nonempty subset of the selected clip's current
    // timeline interval. The retained audio does not move. Extending a clip,
    // deleting it by empty trim, and modifying neighbors are not supported.
    [[nodiscard]] Status trim(Id seen,Id id,Range keep,std::span<const SourceStamp> current) noexcept try {
        if(const auto s=preflight(seen,current);s!=Status::ok) return s;
        const auto found=std::ranges::find(clips_,id,&Clip::id);
        if(found==clips_.end()) return Status::unknownClip;
        const auto place=detail::placement(*found);
        if(!keep.valid() || keep.begin<place.begin || keep.end>place.end) return Status::invalidRange;
        if(keep==place) return Status::unchanged;
        auto draft=clips_;
        auto& c=draft[std::size_t(found-clips_.begin())];
        c.sourceRange={found->sourceRange.begin+(keep.begin-place.begin),found->sourceRange.begin+(keep.end-place.begin)};
        c.timelineBegin=keep.begin;
        commit(std::move(draft));
        return Status::ok;
    } catch(...) {return Status::limit;}

    [[nodiscard]] Status undo(Id seen,std::span<const SourceStamp> current) noexcept {
        if(seen!=revision_) return Status::staleRevision;
        if(history_.empty()) return Status::nothingToUndo;
        if(revision_==std::numeric_limits<Id>::max()) return Status::limit;
        if(const auto s=validate(rate_,history_.back(),current);s!=Status::ok) return s;
        clips_.swap(history_.back());history_.pop_back();++revision_;
        return Status::ok;
    }
private:
    explicit Editor(unsigned rate,std::span<const Clip> clips):rate_(rate) {
        if(!clips.empty()) clips_.assign(clips.begin(),clips.end());
        for(const auto& c:clips_) highestClip_=std::max(highestClip_,c.id);
    }
    [[nodiscard]] Status preflight(Id requested,std::span<const SourceStamp> current) const noexcept {
        if(requested!=revision_) return Status::staleRevision;
        if(revision_==std::numeric_limits<Id>::max()) return Status::limit;
        return validate(rate_,clips_,current);
    }
    void commit(std::vector<Clip> draft) {
        // Reserve history before swapping any observable state.
        history_.push_back(clips_);
        if(history_.size()>maxUndo) history_.erase(history_.begin());
        clips_.swap(draft);++revision_;
    }
    unsigned rate_{};
    Id revision_{1},highestClip_{};
    std::vector<Clip> clips_;
    std::vector<std::vector<Clip>> history_;
};
}
