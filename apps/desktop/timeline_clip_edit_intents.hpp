// SPDX-License-Identifier: MIT
// Metadata-only controller shared by the optional JUCE panel and synthetic QA.
#pragma once
#include "apps/desktop/timeline_project_actions.hpp"
#include <charconv>
#include <string_view>

namespace voxgleam::desktop::timeline_clip_edit {
using timeline_project_actions::View;
using timeline::Clip;
using timeline::Frame;
using timeline::Id;
using timeline::Range;

struct Snapshot {
    View view;
    unsigned rate{};
    bool ready{}, canUndo{};
    std::vector<Clip> clips;
    Id owner{};
    friend bool operator==(const Snapshot&,const Snapshot&)=default;
};
enum class Command { split,trim,undo };
struct Intent {
    View view;
    Command command;
    Id clip{};
    Frame at{};
    Range keep{};
    Id owner{};
    friend bool operator==(const Intent&,const Intent&)=default;
};

// These are frame coordinates, not floating-point times. Do not coerce
// fractional input, signs, whitespace, scientific notation or overflow.
[[nodiscard]] inline std::optional<Frame> frame(std::string_view digits) noexcept {
    if(digits.empty() || digits.size()>20 ||
       !std::ranges::all_of(digits,[](char c){return c>='0' && c<='9';})) return {};
    Frame value{};
    const auto end=digits.data()+digits.size();
    const auto result=std::from_chars(digits.data(),end,value);
    if(result.ec!=std::errc{} || result.ptr!=end) return {};
    return value;
}
[[nodiscard]] inline bool enabled(const Snapshot& s) noexcept {
    return s.ready && s.owner && s.view.instance && s.view.revision && s.view.media &&
           timeline_project_actions::s::d::wire::nonzero(s.view.project) &&
           (s.rate==44100 || s.rate==48000) && s.clips.size()<=timeline::maxClips;
}
[[nodiscard]] inline std::optional<Range> placement(const Clip& c) noexcept {
    if(!c.id || !c.sourceRange.valid() || c.sourceRange.end>c.source.frames) return {};
    const auto n=c.sourceRange.end-c.sourceRange.begin;
    if(c.timelineBegin>timeline::maxFrame-n) return {};
    return Range{c.timelineBegin,c.timelineBegin+n};
}
[[nodiscard]] inline std::optional<Intent> makeIntent(const Snapshot& snapshot,Command command,Id clip=0,
        std::string_view first={},std::string_view second={}) noexcept {
    if(!enabled(snapshot)) return {};
    if(command==Command::undo) {
        if(!snapshot.canUndo || clip || !first.empty() || !second.empty()) return {};
        return Intent{snapshot.view,command,0,0,{},snapshot.owner};
    }
    const auto row=std::ranges::find(snapshot.clips,clip,&Clip::id);
    if(row==snapshot.clips.end()) return {};
    const auto place=placement(*row);
    const auto a=frame(first);
    if(!place || !a) return {};
    switch(command) {
        case Command::split:
            if(second.empty() && *a>place->begin && *a<place->end)
                return Intent{snapshot.view,command,clip,*a,{},snapshot.owner};
            break;
        case Command::trim:
            if(const auto b=frame(second); b && *a>=place->begin && *b<=place->end && *a<*b &&
                Range{*a,*b}!=*place)
                return Intent{snapshot.view,command,clip,0,Range{*a,*b},snapshot.owner};
            break;
        default:break;
    }
    return {};
}

// Owner callback helper. Serialize with project/source changes and use an
// authenticated current catalog, never the panel's projection. This helper
// does not obtain media leases, wait on I/O or install/publish a snapshot.
[[nodiscard]] inline timeline::Status applyChecked(const Intent& intent,const View& live,
        Id owner,timeline::Editor& editor,std::span<const timeline::SourceStamp> sources) noexcept {
    using S=timeline::Status;
    if(!owner || intent.owner!=owner || intent.view!=live || !live.instance || !live.media || !live.revision ||
       !timeline_project_actions::s::d::wire::nonzero(live.project) || live.revision!=editor.revision())
        return S::staleRevision;
    switch(intent.command) {
        case Command::split:
            if(!intent.clip || intent.keep!=Range{}) return S::invalidLayout;
            return editor.split(live.revision,intent.clip,intent.at,sources);
        case Command::trim:
            if(!intent.clip || intent.at) return S::invalidLayout;
            return editor.trim(live.revision,intent.clip,intent.keep,sources);
        case Command::undo:
            if(intent.clip || intent.at || intent.keep!=Range{}) return S::invalidLayout;
            return editor.undo(live.revision,sources);
    }
    return S::invalidLayout;
}
} // namespace voxgleam::desktop::timeline_clip_edit
