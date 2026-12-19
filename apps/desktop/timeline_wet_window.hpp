// SPDX-License-Identifier: MIT
// File-only offline worker bridge; not mounted, no source paths or audio I/O.
#pragma once
#include "apps/desktop/take_arrangement_save.hpp"
#include "apps/desktop/timeline_project_actions.hpp"
#include <functional>

namespace voxgleam::desktop::timeline_wet_window {
namespace edit=timeline;
namespace existing=take_arrangement_preview;
namespace whole=take_arrangement_save;
namespace mix=app::vocal_mix;
namespace io=mix::save;
using Status=existing::Status;
using edit::Frame;
using edit::Id;
using edit::Range;
using edit::SourceStamp;

struct Window {
    timeline_project_actions::View editor;
    Id owner{}, selection{}; // workspace generation and explicit window authorization
    Range extent;            // half-open absolute timeline coordinates, not take time
    friend bool operator==(const Window&,const Window&)=default;
};
struct WetIdentity {
    SourceStamp stamp;
    Id exactLease{}; // independently assigned to the held immutable, verified Wet source
    friend bool operator==(const WetIdentity&,const WetIdentity&)=default;
};
// The host vouches for a verified, immutable, printed Wet source at native
// rate, NOT RAW or any decoded arbitrary path. Reads exactly the requested
// number of source-relative stereo frames (the returned count must match).
// No renderer receives a filename/descriptor or authority to find a source.
using ReadWet=std::function<std::size_t(Frame,std::span<float>,std::span<float>,std::stop_token)>;
struct WetPort { WetIdentity identity; ReadWet read; };
struct Observation {
    Window active;
    const edit::Editor* editor{}; // exact lifetime, serialized on owner worker
    std::vector<WetPort> wet;     // sorted by current, unique take ID
};

struct Authority {
    Window window;
    const edit::Editor* editor{};
    std::vector<WetIdentity> wet;
    [[nodiscard]] bool current(const Observation& now) const noexcept {
        return editor && now.active==window && now.editor==editor &&
            now.editor->revision()==window.editor.revision && wet.size()==now.wet.size() &&
            std::ranges::equal(wet,now.wet,[](const WetIdentity& want,const WetPort& live){
                return want==live.identity && bool(live.read);
            });
    }
};
struct Preview {
    Status status{Status::unavailableSource};
    Authority authority{};
    mix::Rendered rendered{}; // bounded offline WAV; never a save authorization
};

namespace detail {
struct Prepared {
    Status status{Status::unavailableSource};
    Authority authority{};
    unsigned rate{};
    std::vector<float> left{},right{};
    [[nodiscard]] mix::PrintedVocal printed() const & noexcept {
        return {{rate,left,right},authority.window.extent.begin};
    }
    mix::PrintedVocal printed() const &&=delete;
};
struct Piece { std::size_t port{}; Frame sourceBegin{}, targetBegin{}, frames{}; };

[[nodiscard]] inline bool scoped(const Window& wanted,const Observation& now) noexcept {
    const auto& view=wanted.editor;
    return wanted.owner && wanted.selection && view.instance && view.revision && view.media &&
           timeline_project_actions::s::d::wire::nonzero(view.project) &&
           now.active==wanted && now.editor && now.editor->revision()==view.revision;
}

// Worker only. The owner serializes scope/editor changes with the last check,
// supplies a fresh observation (not an echo of the request), and retains exact
// selected source leases. The window may intentionally include leading,
// interior or trailing gaps; these are silence, never compressed out.
using Observe=std::function<Observation()>;
[[nodiscard]] inline Prepared prepare(const Window& chosen,const Observe& observe,std::stop_token stop) noexcept try {
    if(stop.stop_requested())return {Status::cancelled};
    if(!observe)return {Status::unavailableSource};
    const auto before=observe();
    if(stop.stop_requested())return {Status::cancelled};
    if(!scoped(chosen,before))return {Status::staleEdit};
    const auto rate=before.editor->rate();
    if(!chosen.extent.valid() || (rate!=44100 && rate!=48000) ||
       chosen.extent.end-chosen.extent.begin>std::uint64_t(rate)*app::maxSelectionSeconds)
        return {Status::invalidExtent};
    const auto clips=before.editor->clips();
    if(clips.empty())return {Status::emptyArrangement};
    if(before.wet.size()>edit::maxSources)return {Status::invalidArrangement};
    std::vector<SourceStamp> catalog;
    std::vector<WetIdentity> selected;
    catalog.reserve(before.wet.size());selected.reserve(before.wet.size());
    for(const auto& port:before.wet) {
        if(!port.identity.exactLease || !port.read)return {Status::unavailableSource};
        catalog.push_back(port.identity.stamp);selected.push_back(port.identity);
    }
    const auto validated=edit::validate(rate,clips,catalog);
    if(validated==edit::Status::sourceUnavailable)return {Status::unavailableSource};
    if(validated!=edit::Status::ok)return {Status::invalidArrangement};
    std::vector<Piece> pieces;
    pieces.reserve(clips.size());
    for(const auto& clip:clips) {
        if(stop.stop_requested())return {Status::cancelled};
        const auto resolved=before.editor->resolve(clip.id,catalog);
        if(!resolved)return {Status::unavailableSource};
        const auto begin=std::max(resolved->timelineRange.begin,chosen.extent.begin);
        const auto end=std::min(resolved->timelineRange.end,chosen.extent.end);
        if(begin>=end)continue; // no bytes read outside the selected window
        const auto source=std::ranges::lower_bound(catalog,resolved->source.take,{},&SourceStamp::take);
        if(source==catalog.end() || *source!=resolved->source)return {Status::unavailableSource};
        pieces.push_back({std::size_t(source-catalog.begin()),
                         resolved->sourceRange.begin+(begin-resolved->timelineRange.begin),
                         begin-chosen.extent.begin,end-begin});
    }
    const auto n=static_cast<std::size_t>(chosen.extent.end-chosen.extent.begin);
    Prepared out{Status::ready,{chosen,before.editor,std::move(selected)},rate,
                 std::vector<float>(n,0.f),std::vector<float>(n,0.f)};
    // Buffer only the requested window, independent of the original take
    // size. No second decoder or DSP: native Wet frames feed the same mixer.
    for(const auto& piece:pieces) {
        for(Frame at=0;at<piece.frames;) {
            if(stop.stop_requested())return {Status::cancelled};
            const auto count=std::size_t(std::min<Frame>(8192,piece.frames-at));
            const auto dest=std::size_t(piece.targetBegin+at);
            auto l=std::span(out.left).subspan(dest,count),r=std::span(out.right).subspan(dest,count);
            const float missing=std::numeric_limits<float>::quiet_NaN();
            std::ranges::fill(l,missing);std::ranges::fill(r,missing);
            std::size_t got{};
            try {got=before.wet[piece.port].read(piece.sourceBegin+at,l,r,stop);}
            catch(...) {return {Status::unavailableSource};}
            if(stop.stop_requested())return {Status::cancelled};
            if(got!=count)return {Status::unavailableSource};
            at+=count;
        }
    }
    if(stop.stop_requested())return {Status::cancelled};
    const auto stillCurrent=out.authority.current(observe());
    if(stop.stop_requested())return {Status::cancelled};
    if(!stillCurrent)return {Status::staleEdit};
    return out;
} catch(...) {return {Status::storageUnavailable};}
} // namespace detail

// Before presenting/using an async preview, the owner must recheck its live
// Authority on the serialized host. Preview never starts a playback device.
[[nodiscard]] inline Preview preview(const Window& request,const detail::Observe& observe,
                                     std::stop_token stop={}) noexcept try {
    auto source=detail::prepare(request,observe,stop);
    if(source.status!=Status::ready)return {source.status};
    auto rendered=mix::render(source.printed(),std::nullopt,{},stop);
    if(rendered.status==mix::Status::cancelled || stop.stop_requested())return {Status::cancelled};
    if(rendered.status!=mix::Status::ready)return {Status::mixRejected,{},std::move(rendered)};
    const auto stillCurrent=source.authority.current(observe());
    if(stop.stop_requested())return {Status::cancelled};
    if(!stillCurrent)return {Status::staleEdit};
    return {Status::ready,std::move(source.authority),std::move(rendered)};
} catch(...) {return {Status::storageUnavailable};}

struct ExportChoice {
    Window window;
    whole::Destination destination; // exact independent native chooser identity
    friend bool operator==(const ExportChoice&,const ExportChoice&)=default;
};
struct ExportIntent { ExportChoice choice; bool explicitlySaveSelection{}; };
struct ExportObservation { ExportChoice choice; Observation sources; };
struct Saved { std::optional<Status> composition; io::Result result; };
using ObserveExport=std::function<ExportObservation()>;

// Render afresh even if the same window was previewed. The same established
// exclusive WAV writer owns render/stage/cleanup/commit. The host must
// serialize its final observation against workspace/media/chooser mutation,
// keeping the explicitly chosen private local directory stable, as required
// by take_arrangement_save. No replacement, retry, permissions or path scan.
[[nodiscard]] inline Saved saveSelection(const ExportIntent& request,const ObserveExport& observe,
                                         std::stop_token stop={}) noexcept try {
    using S=io::SaveStatus;
    if(!request.explicitlySaveSelection || stop.stop_requested())return {Status::cancelled,{S::cancelled,{},{},0.}};
    const auto& d=request.choice.destination;
    if(!d.chooserRevision || !d.folderIdentity || !d.verifiedPrivateLocal || !io::detail::nameAllowed(d.path))
        return {{},{S::invalidDestination,{},{},0.}};
    const auto active=[&]() {
        if(!observe)return Observation{};
        auto current=observe();
        if(current.choice!=request.choice)return Observation{};
        return std::move(current.sources);
    };
    auto source=detail::prepare(request.choice.window,active,stop);
    if(source.status!=Status::ready) {
        const auto failed=source.status==Status::cancelled?S::cancelled:
                          source.status==Status::staleEdit?S::stale:S::renderRejected;
        return {source.status,{failed,{},{},0.}};
    }
    const auto& w=request.choice.window;
    // Typed writer's source identity is this aggregate program snapshot, not
    // an individual take. Real per-take bindings are checked by Authority.
    const io::Program program{w.owner,w.editor.revision,w.selection,{w.owner,w.editor.media},std::nullopt};
    const io::Approval stamp{program,d.chooserRevision,d.path,true};
    auto result=io::saveNew({stamp,true},{program,source.printed(),std::nullopt,{}},[&]{
        return source.authority.current(active())?stamp:io::Approval{};
    },stop);
    return {Status::ready,std::move(result)};
} catch(...) {return {Status::storageUnavailable,{io::SaveStatus::failed,{},{},0.}};}
} // namespace voxgleam::desktop::timeline_wet_window
