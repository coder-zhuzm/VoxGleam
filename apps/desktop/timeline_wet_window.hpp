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
struct Plan {
    Status status{Status::unavailableSource};
    Authority authority{};
    unsigned rate{};
    std::vector<WetPort> ports{};
    std::vector<Piece> pieces{};
};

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
[[nodiscard]] inline Plan plan(const Window& chosen,const Observe& observe,bool forSave,std::stop_token stop) noexcept try {
    if(stop.stop_requested())return {Status::cancelled};
    if(!observe)return {Status::unavailableSource};
    auto before=observe();
    if(stop.stop_requested())return {Status::cancelled};
    if(!scoped(chosen,before))return {Status::staleEdit};
    const auto rate=before.editor->rate();
    // Export writes a conventional RIFF/WAVE, never RF64 or a truncated preview.
    const Frame limit=forSave?(std::numeric_limits<std::uint32_t>::max()-36u)/6u:
                              Frame(rate)*app::maxSelectionSeconds;
    if(!chosen.extent.valid() || (rate!=44100 && rate!=48000) ||
       chosen.extent.end-chosen.extent.begin>limit)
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
    return {Status::ready,{chosen,before.editor,std::move(selected)},rate,std::move(before.wet),std::move(pieces)};
} catch(...) {return {Status::storageUnavailable};}

[[nodiscard]] inline Prepared prepare(const Window& chosen,const Observe& observe,std::stop_token stop) noexcept try {
    auto source=plan(chosen,observe,false,stop);
    if(source.status!=Status::ready)return {source.status};
    const auto n=static_cast<std::size_t>(chosen.extent.end-chosen.extent.begin);
    Prepared out{Status::ready,std::move(source.authority),source.rate,
                 std::vector<float>(n,0.f),std::vector<float>(n,0.f)};
    // Buffer only the requested window, independent of the original take
    // size. No second decoder or DSP: native Wet frames feed the same mixer.
    for(const auto& piece:source.pieces) {
        for(Frame at=0;at<piece.frames;) {
            if(stop.stop_requested())return {Status::cancelled};
            const auto count=std::size_t(std::min<Frame>(8192,piece.frames-at));
            const auto dest=std::size_t(piece.targetBegin+at);
            auto l=std::span(out.left).subspan(dest,count),r=std::span(out.right).subspan(dest,count);
            const float missing=std::numeric_limits<float>::quiet_NaN();
            std::ranges::fill(l,missing);std::ranges::fill(r,missing);
            std::size_t got{};
            try {got=source.ports[piece.port].read(piece.sourceBegin+at,l,r,stop);}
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

// Render afresh even if the same window was previewed. The bounded block renderer writes through the
// established exclusive file, staging cleanup and no-replace commit primitives. The host must
// serialize its final observation against workspace/media/chooser mutation,
// keeping the explicitly chosen private local directory stable, as required
// by take_arrangement_save. No replacement, retry, permissions or path scan.
namespace detail {
// A transaction owns its staging output and the final no-replace operation;
// the long renderer never opens a destination directly. PathOutput remains
// the explicit stable-folder contract for non-UI callers.
class PathOutput {
public:
    explicit PathOutput(const ExportChoice& choice): d_(choice.destination.path) {}
    [[nodiscard]] io::SaveStatus begin() {
        using S=io::SaveStatus;
        if(!io::detail::plainParent(d_.parent_path()))return S::invalidDestination;
        if(app::detail::existsEntry(d_))return S::alreadyExists;
        try {
            stage_.emplace(d_,false);
            std::string leaf="mix.wav";
            temp_=stage_->stage/leaf;
            stage_->produced.reserve(1);
            file_.emplace(temp_);
            if(!*file_)return S::failed;
            stage_->produced.push_back(std::move(leaf));
            return S::saved; // staging ready, not committed
        } catch(...) {return collision();}
    }
    [[nodiscard]] bool append(std::span<const char> block) {return file_->append(block);}
    [[nodiscard]] bool finish() {return file_->finish();}
    [[nodiscard]] io::SaveStatus publish(std::stop_token stop) {
        using S=io::SaveStatus;
        try {
            if(!io::detail::plainParent(d_.parent_path()))return S::invalidDestination;
            if(stop.stop_requested())return S::cancelled;
            app::detail::renameNoReplace(temp_,d_);
            return S::saved;
        } catch(...) {return collision();}
    }
private:
    [[nodiscard]] io::SaveStatus collision() const {
        return app::detail::existsEntry(d_)?io::SaveStatus::alreadyExists:io::SaveStatus::failed;
    }
    const io::fs::path& d_;
    io::fs::path temp_;
    std::optional<app::detail::Batch> stage_;
    std::optional<io::detail::NewFile> file_;
};

template<class Output>
[[nodiscard]] inline Saved saveSelectionThrough(const ExportIntent& request,const ObserveExport& observe,
                                                Output& file,std::stop_token stop) noexcept try {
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
    using Mix=mix::Status;
    auto source=detail::plan(request.choice.window,active,true,stop);
    const auto rejected=[](Status composition,S result,std::optional<Mix> rendering={}) {
        return Saved{composition,{result,{},rendering,0.}};
    };
    const auto interrupted=[&]() -> std::optional<Saved> {
        if(stop.stop_requested())return rejected(Status::cancelled,S::cancelled);
        const bool fresh=source.authority.current(active());
        if(stop.stop_requested())return rejected(Status::cancelled,S::cancelled);
        if(!fresh)return rejected(Status::staleEdit,S::stale);
        return {};
    };
    if(source.status!=Status::ready)return rejected(source.status,source.status==Status::cancelled?S::cancelled:
            source.status==Status::staleEdit?S::stale:S::renderRejected);
    if(auto failed=interrupted())return *failed;
    const auto& w=request.choice.window;
    const auto frames=w.extent.end-w.extent.begin;
    const io::Program program{w.owner,w.editor.revision,w.selection,{w.owner,w.editor.media},std::nullopt};
    // Construct everything which could allocate for the result BEFORE publishing.
    Saved saved{Status::ready,{S::saved,io::FileReceipt{d.path,program,source.rate,w.extent.begin,frames},Mix::ready,0.}};
    if(const auto staged=file.begin();staged!=S::saved)return rejected(Status::storageUnavailable,staged);
    {
        const auto header=recording::pcm24::header(source.rate,2,static_cast<std::uint32_t>(frames*6));
        if(!file.append(header))return rejected(Status::storageUnavailable,S::failed);

        // One plan and bounded storage for the entire edit. Each source offset is
        // relative to the exact registered Wet. Gaps are written as real silence.
        constexpr std::size_t block=8192;
        std::array<float,block> left,right;
        std::array<char,block*6> silence{};
        std::size_t index{};
        for(Frame at=0;at<frames;) {
            if(auto failed=interrupted())return *failed;
            const auto* piece=index<source.pieces.size()?&source.pieces[index]:nullptr;
            if(!piece || at<piece->targetBegin) {
                const auto count=std::size_t(std::min<Frame>(block,(piece?piece->targetBegin:frames)-at));
                if(!file.append(std::span(silence).first(6*count)))return rejected(Status::storageUnavailable,S::failed);
                at+=count;
                continue;
            }
            const auto used=at-piece->targetBegin;
            const auto count=std::size_t(std::min<Frame>(block,piece->frames-used));
            auto l=std::span(left).first(count),r=std::span(right).first(count);
            std::ranges::fill(l,std::numeric_limits<float>::quiet_NaN());
            std::ranges::fill(r,std::numeric_limits<float>::quiet_NaN());
            std::size_t got{};
            try {got=source.ports[piece->port].read(piece->sourceBegin+used,l,r,stop);}
            catch(...) {return rejected(Status::unavailableSource,S::renderRejected);}
            if(stop.stop_requested())return rejected(Status::cancelled,S::cancelled);
            if(got!=count)return rejected(Status::unavailableSource,S::renderRejected);
            auto rendered=mix::render({{source.rate,l,r},w.extent.begin+at},std::nullopt,{},stop);
            if(stop.stop_requested() || rendered.status==Mix::cancelled)return rejected(Status::cancelled,S::cancelled);
            if(rendered.status!=Mix::ready)return {Status::mixRejected,{S::renderRejected,{},rendered.status,rendered.samplePeak}};
            if(!file.append(std::span(rendered.wav).subspan(header.size())))return rejected(Status::storageUnavailable,S::failed);
            saved.result.samplePeak=std::max(saved.result.samplePeak,rendered.samplePeak);
            at+=count;
            if(used+count==piece->frames)++index;
        }
        if(!file.finish())return rejected(Status::storageUnavailable,S::failed);
        if(auto failed=interrupted())return *failed;
        const auto status=file.publish(stop);
        return status==S::saved?std::move(saved):rejected(
            status==S::cancelled?Status::cancelled:status==S::stale?Status::staleEdit:Status::storageUnavailable,status);
    }
} catch(...) {return {Status::storageUnavailable,{io::SaveStatus::failed,{},{},0.}};}
} // namespace detail
[[nodiscard]] inline Saved saveSelection(const ExportIntent& request,const ObserveExport& observe,
                                         std::stop_token stop={}) noexcept {
    detail::PathOutput file(request.choice);
    return detail::saveSelectionThrough(request,observe,file,stop);
}
} // namespace voxgleam::desktop::timeline_wet_window
