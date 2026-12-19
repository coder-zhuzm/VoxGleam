#pragma once
#include "apps/desktop/completed_vocal_pair.hpp"
#include "core/timeline/take_edits.hpp"
#include "core/use_case/vocal_mix.hpp"
#include <array>
#include <optional>
#include <stop_token>
#include <utility>
#include <vector>

namespace voxgleam::desktop::take_arrangement_preview {
namespace edit=voxgleam::timeline;
namespace mix=voxgleam::app::vocal_mix;
using completed_vocal::Pair;
using completed_vocal::Ticket;

// The session-scoped timeline lineage is the non-reused review owner + the
// exact saved take version within that owner. The full Ticket (including
// intent and lease) must still authenticate this Pair. No ID, timebase,
// path, samples or replacement receipt is accepted from the editor here.
[[nodiscard]] inline std::optional<edit::SourceStamp> sourceStamp(const Pair& source,const Ticket& current) noexcept {
    const auto verified=source.timeline(current);
    if(!verified || !verified->frames || (verified->rate!=44100 && verified->rate!=48000) ||
       verified->firstFrame>edit::maxFrame-verified->frames) return {};
    return edit::SourceStamp{current.owner,current.savedVersion,verified->rate,verified->firstFrame,verified->frames};
}

enum class Status { ready, staleEdit, unavailableSource, emptyArrangement, invalidArrangement,
                    invalidExtent, cancelled, storageUnavailable, mixRejected };
struct Preparation;
[[nodiscard]] inline Preparation materialize(const Pair&,const Ticket&,const edit::Editor&,edit::Id,
                                             edit::Range,std::stop_token={}) noexcept;

// Own the arrays until synchronous Mix returns. The plan is an offline
// snapshot of an approved edit revision, not media provenance or permission
// to save; it cannot open a file. Future Save must independently check its
// current exact source/choice, then re-run materialize with fresh inputs.
class WetProgram final {
public:
    WetProgram(WetProgram&&) noexcept=default;
    WetProgram& operator=(WetProgram&&) noexcept=default;
    WetProgram(const WetProgram&)=delete;
    WetProgram& operator=(const WetProgram&)=delete;
    [[nodiscard]] edit::SourceStamp source() const noexcept {return source_;}
    [[nodiscard]] Ticket ticket() const noexcept {return ticket_;}
    [[nodiscard]] edit::Id editRevision() const noexcept {return revision_;}
    [[nodiscard]] edit::Range extent() const noexcept {return extent_;}
    [[nodiscard]] mix::PrintedVocal printed() const & noexcept {
        return {{source_.rate,left_,right_},extent_.begin};
    }
    mix::PrintedVocal printed() const &&=delete;
private:
    friend Preparation materialize(const Pair&,const Ticket&,const edit::Editor&,edit::Id,edit::Range,std::stop_token) noexcept;
    WetProgram(edit::SourceStamp source,Ticket ticket,edit::Id revision,edit::Range span)
        : source_(source),ticket_(ticket),revision_(revision),extent_(span),
          left_(std::size_t(span.end-span.begin),0.f),right_(left_.size(),0.f) {}
    edit::SourceStamp source_;
    Ticket ticket_;
    edit::Id revision_{};
    edit::Range extent_;
    std::vector<float> left_,right_;
};
struct Preparation {
    Status status{Status::unavailableSource};
    std::optional<WetProgram> wet{};
};

// Worker only. The host holds the immutable Pair and the editor state stable
// throughout the call, and rechecks the exact Ticket, editor instance/visit
// and edit revision before applying an async result. The common project span
// must contain every slice: no hidden clipping, ripple or implicit origin.
[[nodiscard]] inline Preparation materialize(const Pair& original,const Ticket& current,
        const edit::Editor& editor,edit::Id seenRevision,edit::Range extent,std::stop_token stop) noexcept try {
    if(stop.stop_requested()) return {Status::cancelled};
    if(seenRevision!=editor.revision()) return {Status::staleEdit};
    const auto stamp=sourceStamp(original,current);
    if(!stamp) return {Status::unavailableSource};
    if(editor.clips().empty()) return {Status::emptyArrangement};
    if(!extent.valid() || extent.end-extent.begin>std::uint64_t(stamp->rate)*app::maxSelectionSeconds)
        return {Status::invalidExtent};
    const std::array catalog{*stamp}; // deliberately cannot rebound a clip to a different source
    const auto state=edit::validate(editor.rate(),editor.clips(),catalog);
    if(state==edit::Status::sourceUnavailable) return {Status::unavailableSource};
    if(state!=edit::Status::ok) return {Status::invalidArrangement};
    // Resolve once before allocation. Frame mapping uses the existing edit
    // contract, not a second split/trim implementation or raw file decoding.
    std::array<edit::Resolved,edit::maxClips> pieces;
    std::size_t count{};
    for(const auto& clip:editor.clips()) {
        if(stop.stop_requested()) return {Status::cancelled};
        const auto exact=editor.resolve(clip.id,catalog);
        if(!exact || exact->source!=*stamp) return {Status::unavailableSource};
        if(exact->timelineRange.begin<extent.begin || exact->timelineRange.end>extent.end) return {Status::invalidExtent};
        pieces[count++]=*exact;
    }
    WetProgram out(*stamp,current,seenRevision,extent);
    for(const auto& piece:std::span(pieces).first(count)) {
        const auto length=piece.sourceRange.end-piece.sourceRange.begin;
        const auto dst=std::size_t(piece.timelineRange.begin-extent.begin);
        for(edit::Frame i=0;i<length;++i) {
            if(i%4096==0 && stop.stop_requested()) return {Status::cancelled};
            const auto frame=original.at(current,completed_vocal::Lane::printedVocal,piece.sourceRange.begin+i);
            if(!frame) return {Status::unavailableSource};
            out.left_[dst+std::size_t(i)]=frame->left;
            out.right_[dst+std::size_t(i)]=frame->right;
        }
    }
    if(stop.stop_requested()) return {Status::cancelled};
    return {Status::ready,std::move(out)};
} catch(...) {return {Status::storageUnavailable};}

struct Result {
    Status status{Status::unavailableSource};
    edit::SourceStamp source{};
    Ticket ticket{};
    edit::Id editRevision{};
    edit::Range extent{};
    mix::Rendered rendered{};
};
[[nodiscard]] inline Result render(const Pair& source,const Ticket& current,
        const edit::Editor& editor,edit::Id seenRevision,edit::Range extent,std::stop_token stop={}) noexcept {
    auto prep=materialize(source,current,editor,seenRevision,extent,stop);
    if(!prep.wet) return {prep.status};
    auto result=mix::render(prep.wet->printed(),std::nullopt,{},stop);
    if(result.status==mix::Status::cancelled) return {Status::cancelled};
    if(result.status!=mix::Status::ready) return {Status::mixRejected,{}, {},0,{},std::move(result)};
    return {Status::ready,prep.wet->source(),prep.wet->ticket(),prep.wet->editRevision(),prep.wet->extent(),std::move(result)};
}
}
