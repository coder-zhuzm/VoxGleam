// SPDX-License-Identifier: MIT
// Worker-only adapter for future native lease-capable project Owner.
// Existing file-only Workbench does not expose these read capabilities.
#pragma once
#include "apps/desktop/timeline_workbench_audition_session.hpp"
#include "apps/desktop/timeline_native_wet_host.hpp"

namespace voxgleam::desktop::timeline_workbench_audition_session {
namespace native=timeline_native_wet_host;

#if (defined(__linux__) && defined(SYS_renameat2) && defined(O_PATH)) || \
    (defined(__APPLE__) && defined(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES) && \
     defined(IOPOL_MATERIALIZE_DATALESS_FILES_OFF) && defined(SF_DATALESS) && defined(O_NOFOLLOW_ANY))

struct RuntimeWet {
    native::Lease::Handle approved;
    std::stop_token lifetime; // from the actual native lease owner, not from the audition visit
    friend bool operator==(const RuntimeWet&,const RuntimeWet&)=default;
};
struct NativeSources {
    Project project;
    const timeline::Editor* editor{}; // worker loan from the exact matching editor
    std::vector<RuntimeWet> selected;
};
using NativeNow=std::function<NativeSources()>;

namespace detail {
[[nodiscard]] inline bool matches(const NativeSources& s,const w::Window& w) noexcept {
    return s.project.owner==w.owner && s.project.view==w.editor && s.editor &&
           s.editor->revision()==w.editor.revision && s.editor->rate()==s.project.rate &&
           w.extent.begin>=s.project.extent.begin && w.extent.end<=s.project.extent.end;
}
[[nodiscard]] inline native::Active active(const NativeNow& source,const WindowNow& window) {
    const auto exact=window();
    if(!exact)return {};
    auto now=source();
    if(!matches(now,*exact) || window()!=exact || now.selected.size()>timeline::maxSources)return {};
    native::Active result{*exact,now.editor,{}};
    result.sources.reserve(now.selected.size());
    for(auto& s:now.selected) {
        if(s.approved && s.lifetime.stop_possible() && !s.lifetime.stop_requested())
            result.sources.push_back(std::move(s.approved));
    }
    return result;
}
[[nodiscard]] inline std::optional<o::SourceWitness> bindWitness(
        const NativeNow& source,const WindowNow& window,const w::Authority& proof,std::stop_token stop) {
    if(!source || !window || stop.stop_requested() || window()!=proof.window)return {};
    const auto before=source();
    if(!matches(before,proof.window) || before.editor!=proof.editor ||
       before.selected.size()>timeline::maxSources)return {};
    if(!native::current(proof,[&]{return active(source,window);},stop))return {};
    const auto after=source();
    if(!matches(after,proof.window) || before.project!=after.project || before.editor!=after.editor ||
       before.selected!=after.selected || window()!=proof.window || stop.stop_requested())return {};
    o::SourceWitness result;
    result.reserve(proof.wet.size());
    for(const auto& id:proof.wet) {
        const auto i=std::ranges::find_if(after.selected,[&](const auto& entry){
            return entry.approved && entry.approved->identity()==id;
        });
        if(i==after.selected.end() || !i->lifetime.stop_possible() || i->lifetime.stop_requested())return {};
        result.push_back({id,i->lifetime});
    }
    if(!o::witnessLive(result) || stop.stop_requested())return {};
    return result;
}
}

// Reuse native verification and selected-Wet rendering. The output witness
// is simply the existing authenticated per-source stop state; if the project
// can only provide a metadata callback/boolean, it cannot use this adapter.
[[nodiscard]] inline MediaPorts nativeMedia(NativeNow source) {
    if(!source)return {};
    return {
        [source](const w::Window& requested,const WindowNow& window,std::stop_token stop){
            return native::preview(requested,[&]{return detail::active(source,window);},stop);
        },
        [source](const w::Authority& proof,const WindowNow& window,std::stop_token stop){
            return detail::bindWitness(source,window,proof,stop);
        }
    };
}
#endif
}
