#pragma once

#include "apps/desktop/completed_vocal_pair.hpp"
#include "core/timeline/take_edits.hpp"
#include <algorithm>
#include <optional>

namespace voxgleam::desktop::selected_backing_interval {
namespace time=voxgleam::timeline;
using completed_vocal::Pair;
using completed_vocal::Ticket;
using time::Frame;
using time::Range;

// The host issues one fresh revision for each deliberate backing-file
// chooser. A new input, new take, Clear or Back must retire that revision.
// A snapshot delivered for one exact Pair never satisfies a newer claim.
struct Choice {
    Ticket take;
    time::Id chooserRevision{};
    friend bool operator==(const Choice&,const Choice&)=default;
    [[nodiscard]] bool valid() const noexcept {return take.valid() && chooserRevision;}
};

// Metadata from a validated, still-owned backing read. This logic is NOT
// file authority. The host must separately tie Choice to the exact pinned
// reader's live identity, and must not use RAW, Wet or a known mix as backing.
struct Backing {
    Choice pickedBy;
    unsigned rate{}, channels{};
    Frame frames{};
    friend bool operator==(const Backing&,const Backing&)=default;
};

struct Request {
    Choice current;
    Range wet; // relative to this current paired take, never hardware clock
    Frame backingOffset{}; // backing source frame zero, relative to the same take
    friend bool operator==(const Request&,const Request&)=default;
};
struct Plan {
    Request request;
    Backing backing;
    Range output;          // always the original user-selected Wet half-open range
    Range overlap;         // project interval where selected backing contributes
    Range backingRead;     // exact relative source span; no source trimming/writes
    friend bool operator==(const Plan&,const Plan&)=default;
};

enum class Status { ready, stale, invalidWetRange, invalidBacking, rateMismatch, offsetOutOfBounds, noOverlap };
struct Result {Status status{Status::stale};std::optional<Plan> plan;};

// No auto-align, loop, resampling, output, PCM math or file writes. Nothing
// outside Wet's selected bounds is added to the export. Keep this complete
// mapping for review: a later changed range must be shown and reconfirmed.
[[nodiscard]] inline Result resolve(const Pair& sealed,const Request& request,const Backing& backing) noexcept {
    if(!request.current.valid() || request.current!=backing.pickedBy) return {};
    const auto take=sealed.timeline(request.current.take);
    if(!take) return {};
    if(!request.wet.valid() || request.wet.end>take->frames) return {Status::invalidWetRange,{}};
    const auto cap=Frame(take->rate)*voxgleam::app::maxSelectionSeconds;
    if((backing.rate!=44100 && backing.rate!=48000) || (backing.channels!=1 && backing.channels!=2) ||
       !backing.frames || backing.frames>Frame(backing.rate)*voxgleam::app::maxSelectionSeconds)
        return {Status::invalidBacking,{}};
    if(backing.rate!=take->rate) return {Status::rateMismatch,{}};
    if(request.backingOffset>cap || backing.frames>time::maxFrame-request.backingOffset)
        return {Status::offsetOutOfBounds,{}};
    const Range overlap{std::max(request.wet.begin,request.backingOffset),
                        std::min(request.wet.end,request.backingOffset+backing.frames)};
    if(!overlap.valid()) return {Status::noOverlap,{}};
    const Range read{overlap.begin-request.backingOffset,overlap.end-request.backingOffset};
    return {Status::ready,Plan{request,backing,request.wet,overlap,read}};
}

// Exact reviewed geometry must still match after edits or a picker reply.
// This is only one guard before a worker render/save; it cannot authorize
// file bytes, invent a chooser gesture or replace pinned identity checks.
[[nodiscard]] inline bool confirms(const Plan& shown,const Pair& sealed,
        const Request& current,const Backing& backing,bool explicitlyConfirmed) noexcept {
    if(!explicitlyConfirmed) return false;
    const auto live=resolve(sealed,current,backing);
    return live.status==Status::ready && live.plan && *live.plan==shown;
}
} // namespace voxgleam::desktop::selected_backing_interval
