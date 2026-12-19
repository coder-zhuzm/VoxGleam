#pragma once
#include "apps/desktop/take_arrangement_preview.hpp"
#include "core/use_case/vocal_mix_save.hpp"
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <stop_token>
#include <utility>

namespace voxgleam::desktop::take_arrangement_save {
namespace preview=take_arrangement_preview;
namespace edit=voxgleam::timeline;
namespace mix=voxgleam::app::vocal_mix;
namespace io=mix::save;
namespace fs=std::filesystem;
using io::SaveStatus;
using preview::Pair;
using preview::Ticket;

enum class AudioRole { unknown, backing, printedVocal, raw, alreadyMixed };
struct BackingStamp {
    AudioRole role{AudioRole::unknown};
    edit::Id id{}, revision{};
    unsigned rate{}, channels{};
    edit::Frame startFrame{}, frames{};
    friend bool operator==(const BackingStamp&,const BackingStamp&)=default;
};
struct Attenuation {
    double wet=1.,backing=1.;
    friend bool operator==(const Attenuation&,const Attenuation&)=default;
};
// This is an explicit whole arrangement export, not a conveniently chosen
// clip ID, and not an excerpt. Its extent must enclose every retained piece.
// The program contains exactly one previously sealed Wet source.
struct WholeArrangement {
    edit::Id editorInstance{}, revision{};
    edit::Range extent;
    Ticket ticket;
    edit::SourceStamp sealedWet;
    std::optional<BackingStamp> backing;
    Attenuation gain;
    friend bool operator==(const WholeArrangement&,const WholeArrangement&)=default;
};
struct Destination {
    edit::Id chooserRevision{}, folderIdentity{};
    fs::path path;
    bool verifiedPrivateLocal{};
    friend bool operator==(const Destination&,const Destination&)=default;
};
struct Approval {
    WholeArrangement arrangement;
    Destination destination;
    friend bool operator==(const Approval&,const Approval&)=default;
};
struct Intent { Approval approval; bool explicitlySaveWholeArrangement{}; };
struct BackingRead { BackingStamp stamp; mix::Backing data; };
struct Inputs {
    edit::Id editorInstance{};
    const edit::Editor& editor;
    const Pair& sealed;
    std::optional<BackingRead> backing;
    Attenuation gain;
};
struct Observed {
    // Host rechecks actual current generations and exact native folder
    // identity; the worker must not get an echo of its previous intent.
    Approval approval;
    const edit::Editor* editor{};
    const Pair* sealed{};
};
struct Saved {
    Approval approval;
    unsigned rate{};
    edit::Frame firstFrame{}, frames{};
};
struct Result {
    SaveStatus status{SaveStatus::failed};
    std::optional<Saved> file;
    std::optional<preview::Status> materialization;
    std::optional<mix::Status> rendering;
    double samplePeak{};
};

namespace detail {
[[nodiscard]] inline bool gainValid(double g) noexcept {
    return std::isfinite(g) && g>=0. && g<=1.;
}
[[nodiscard]] inline bool sourceMatches(const WholeArrangement& w,const Inputs& i) noexcept {
    if(!w.editorInstance || w.editorInstance!=i.editorInstance || !w.revision ||
       w.revision!=i.editor.revision() || !w.extent.valid() || w.gain!=i.gain ||
       !gainValid(i.gain.wet) || !gainValid(i.gain.backing)) return false;
    const auto stamp=preview::sourceStamp(i.sealed,w.ticket);
    if(!stamp || *stamp!=w.sealedWet || w.backing.has_value()!=i.backing.has_value()) return false;
    if(!i.backing) return true;
    const auto& exact=*i.backing;
    const auto& a=exact.data.audio;
    const auto& got=exact.stamp;
    return got==*w.backing && got.role==AudioRole::backing && got.id && got.revision &&
        got.rate==a.sampleRate && got.startFrame==exact.data.startFrame && got.frames && got.frames==a.left.size() &&
        (got.channels==1?a.right.empty():got.channels==2 && a.right.size()==a.left.size());
}
}

// Worker only, unmounted by default. Host keeps the editor and sealed Pair
// alive and serializes exact observation against user edits/retirement and
// commit, supplies authenticated immutable backing, and controls a trusted,
// stable private local directory. Re-run materialization and rendering on
// every intent; the in-memory preview itself is never a write authorization.
// Like the single-clip save, this is ordinary no-replace publication, not
// protection against a concurrent hostile owner of the staging directory.
template<class Observe>
[[nodiscard]] Result saveNew(const Intent& intent,const Inputs& in,Observe&& observe,
                             std::stop_token stop={}) noexcept {
    const auto reject=[](SaveStatus s) noexcept {return Result{s,{},{},{},0.};};
    if(!intent.explicitlySaveWholeArrangement || stop.stop_requested()) return reject(SaveStatus::cancelled);
    const auto& choice=intent.approval;
    const auto& key=choice.arrangement;
    const auto& target=choice.destination;
    if(!detail::sourceMatches(key,in)) return reject(SaveStatus::stale);
    if(!target.chooserRevision || !target.folderIdentity || !target.verifiedPrivateLocal)
        return reject(SaveStatus::invalidDestination);
    try {
        if(!io::detail::nameAllowed(target.path)) return reject(SaveStatus::invalidDestination);
        const auto fresh=[&] {
            const auto now=observe();
            return now.approval==choice && now.editor==&in.editor && now.sealed==&in.sealed &&
                   detail::sourceMatches(key,in);
        };
        if(!fresh()) return reject(SaveStatus::stale);
        if(!io::detail::plainParent(target.path.parent_path())) return reject(SaveStatus::invalidDestination);
        if(app::detail::existsEntry(target.path)) return reject(SaveStatus::alreadyExists);

        const auto plan=preview::materialize(in.sealed,key.ticket,in.editor,key.revision,key.extent,stop);
        if(plan.status==preview::Status::cancelled || stop.stop_requested()) return reject(SaveStatus::cancelled);
        if(!plan.wet) return {SaveStatus::renderRejected,{},plan.status,{},0.};
        const auto& wet=*plan.wet;
        if(wet.source()!=key.sealedWet || wet.ticket()!=key.ticket || wet.editRevision()!=key.revision ||
           wet.extent()!=key.extent) return reject(SaveStatus::stale);
        const auto rendered=mix::render(wet.printed(),
            in.backing?std::optional<mix::Backing>{in.backing->data}:std::nullopt,
            {key.gain.wet,key.gain.backing},stop);
        if(rendered.status==mix::Status::cancelled || stop.stop_requested()) return reject(SaveStatus::cancelled);
        if(rendered.status!=mix::Status::ready)
            return {SaveStatus::renderRejected,{},plan.status,rendered.status,rendered.samplePeak};
        if(!fresh()) return reject(SaveStatus::stale);
        if(stop.stop_requested()) return reject(SaveStatus::cancelled);

        // This writes only the derived, freshly generated waveform. Reuse
        // the existing writer, cleanup and final atomic no-replace operation.
        Result saved{SaveStatus::saved,Saved{choice,wet.source().rate,rendered.startFrame,rendered.frames},
                     plan.status,mix::Status::ready,rendered.samplePeak};
        app::detail::Batch pending(target.path,false);
        std::string leaf="mix.wav";
        const auto temporary=pending.stage/leaf;
        pending.produced.reserve(1);
        {
            io::detail::NewFile file(temporary);
            if(!file) return reject(SaveStatus::failed);
            pending.produced.push_back(std::move(leaf));
            std::span<const char> remaining(rendered.wav);
            while(!remaining.empty()) {
                if(stop.stop_requested()) return reject(SaveStatus::cancelled);
                const auto block=remaining.first(std::min<std::size_t>(65536,remaining.size()));
                if(!file.append(block)) return reject(SaveStatus::failed);
                remaining=remaining.subspan(block.size());
            }
            if(!file.finish()) return reject(SaveStatus::failed);
        }
        if(!fresh()) return reject(SaveStatus::stale);
        if(!io::detail::plainParent(target.path.parent_path())) return reject(SaveStatus::invalidDestination);
        if(stop.stop_requested()) return reject(SaveStatus::cancelled);
        app::detail::renameNoReplace(temporary,target.path);
        return saved;
    } catch(...) {
        try {if(app::detail::existsEntry(target.path)) return reject(SaveStatus::alreadyExists);}
        catch(...) {}
        return reject(SaveStatus::failed);
    }
}
}
