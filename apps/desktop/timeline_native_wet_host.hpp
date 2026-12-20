// SPDX-License-Identifier: MIT
// Unmounted worker-only integration. There is no path-based source fallback,
// device control, transport, or implicit enrollment of saved metadata.
#pragma once
#include "apps/desktop/timeline_wet_window.hpp"
#include "core/recording/native_paired_take_reader.hpp"

namespace voxgleam::desktop::timeline_native_wet_host {
namespace w=timeline_wet_window;
namespace n=recording::native_paired_take_reader;
namespace g=n::g;
namespace r=n::r;

#if (defined(__linux__) && defined(SYS_renameat2) && defined(O_PATH)) || \
    (defined(__APPLE__) && defined(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES) && \
     defined(IOPOL_MATERIALIZE_DATALESS_FILES_OFF) && defined(SF_DATALESS) && defined(O_NOFOLLOW_ANY))
inline constexpr bool supported=n::supported;

// This object can only be constructed from one independently verified and
// successfully adopted native choice. Lifetime of the original selection is
// tracked separately from the current timeline window's authorization.
class Lease final {
public:
    using SelectionCurrent=std::function<bool(const g::Scope&,g::Id)>;
    using OperationCurrent=std::function<bool()>;
    using Handle=std::shared_ptr<const Lease>;

    // Called on the serialized owner worker at native adoption, instead of a
    // redundant adopt then reopen by name. Runtime take and lease IDs are
    // non-reused values from the owner, never from a project file.
    [[nodiscard]] static Handle adopt(n::Prepared paired,std::shared_ptr<const n::nc::Store> catalog,
            g::Id observation,w::Id runtimeTake,w::Id exactLease,SelectionCurrent stillSelected,
            std::stop_token stop={}) noexcept try {
        const auto selected=paired.selection();
        if(!catalog || !runtimeTake || !exactLease || !observation || !stillSelected ||
           !selected.explicitComplete || !selected.scope.owner || !selected.handoff ||
           stop.stop_requested())return {};
        std::optional<r::Fields> sealed;
        const auto outcome=paired.adopt(*catalog,selected.scope,selected.handoff,observation,stillSelected,
                                       [&](const r::Fields& accepted){sealed=accepted;},stop);
        if(outcome!=g::Status::approved || !sealed || sealed->take!=paired.take() ||
           sealed->project!=selected.scope.project || stop.stop_requested())return {};
        return Handle(new Lease(std::move(paired),std::move(catalog),selected,observation,
                                runtimeTake,exactLease,*sealed,std::move(stillSelected)));
    } catch(...) {return {};}

    [[nodiscard]] const r::Fields& seal() const noexcept {return sealed_;}
    [[nodiscard]] w::Id owner() const noexcept {return selected_.scope.owner;}
    [[nodiscard]] const w::WetIdentity& identity() const noexcept {return identity_;}
    [[nodiscard]] const g::Selection& selection() const noexcept {return selected_;}

    [[nodiscard]] timeline_project_actions::s::d::Binding projectBinding() const noexcept {
        return {sealed_.take,sealed_.incarnation,sealed_.rawPcm,sealed_.wetPcm,identity_.stamp};
    }

    // Fresh file/registration observation; must be on worker, not UI.
    [[nodiscard]] bool available(const OperationCurrent& operation,std::stop_token stop) const noexcept {
        auto current=[&](const g::Scope& scope,g::Id handoff) {
            return operation && operation() && stillSelected_(scope,handoff);
        };
        const auto seen=paired_.reobserve(*catalog_,selected_.scope,selected_.handoff,observation_,current,stop);
        return seen && seen->registration && seen->selection && *seen->selection==selected_ &&
               seen->registration->sealed==sealed_ && seen->registration->objects==selected_.objects;
    }

    [[nodiscard]] std::size_t read(w::Frame at,std::span<float> l,std::span<float> r,
            const OperationCurrent& operation,std::stop_token stop) const noexcept {
        if(l.empty() || l.size()!=r.size() || l.size()>n::maxWetReadFrames || stop.stop_requested())return 0;
        auto current=[&](const g::Scope& scope,g::Id handoff) {
            return operation && operation() && stillSelected_(scope,handoff);
        };
        std::array<std::uint8_t,n::maxWetReadFrames*6> buffer;
        const auto packed=std::span(buffer).first(l.size()*6);
        if(paired_.readWetRange(at,packed,*catalog_,selected_.scope,selected_.handoff,observation_,current,stop)
           !=n::WetRead::read || stop.stop_requested())return 0;
        for(std::size_t i=0;i<l.size();++i) {
            l[i]=sample(packed.data()+6*i);r[i]=sample(packed.data()+6*i+3);
        }
        return l.size();
    }

private:
    Lease(n::Prepared p,std::shared_ptr<const n::nc::Store> catalog,g::Selection selected,
           g::Id observation,w::Id runtimeTake,w::Id exactLease,r::Fields sealed,SelectionCurrent current)
        : paired_(std::move(p)),catalog_(std::move(catalog)),selected_(selected),observation_(observation),
          sealed_(sealed),identity_{{runtimeTake,sealed.incarnation,sealed.rate,sealed.firstFrame,sealed.frames},exactLease},
          stillSelected_(std::move(current)) {}
    [[nodiscard]] static float sample(const std::uint8_t* p) noexcept {
        const auto raw=std::uint32_t(p[0])|(std::uint32_t(p[1])<<8)|(std::uint32_t(p[2])<<16);
        const auto pcm=static_cast<std::int32_t>(raw)-(raw&0x800000u ? 0x1000000 : 0);
        // All signed PCM24 values are exactly representable in normalized float.
        return static_cast<float>(pcm)/8388608.0f;
    }

    n::Prepared paired_;
    std::shared_ptr<const n::nc::Store> catalog_;
    g::Selection selected_;
    g::Id observation_{};
    r::Fields sealed_;
    w::WetIdentity identity_;
    SelectionCurrent stillSelected_;
};

struct Active {
    w::Window window;
    const timeline::Editor* editor{};
    std::vector<Lease::Handle> sources; // exact user-confirmed current catalog in runtime take order
};
// Pure serialized owner observation of CURRENT editor/window/grants, not a
// saved copy of the Intent. It must not itself inspect any media or wait on a
// worker. The bridge separately verifies native registrations and exact reads.
using ObserveActive=std::function<Active()>;
struct ExportActive {w::ExportChoice choice; Active work;};
using ObserveExport=std::function<ExportActive()>;

namespace detail {
[[nodiscard]] inline bool sameWindow(const w::Window& expected,const Active& seen) noexcept {
    const auto& view=expected.editor;
    return expected.owner && expected.selection && view.instance && view.media && view.revision &&
           r::detail::nonzero(view.project) && seen.window==expected && seen.editor &&
           seen.editor->revision()==view.revision;
}

// This object stays on the serial worker that owns the observed editor.
// Its WetPort callbacks borrow that worker's current-observation contract, not
// a captured Active/view. No callback escapes preview()/saveSelection().
[[nodiscard]] inline w::Observation ports(const w::Window& wanted,const ObserveActive& observe,
                                           std::stop_token stop) {
    if(!observe || stop.stop_requested())return {};
    const auto active=observe();
    if(!sameWindow(wanted,active) || active.sources.size()>timeline::maxSources)return {};
    w::Observation out{active.window,active.editor,{}};
    out.wet.reserve(active.sources.size());
    std::vector<r::Key> sealedKeys;
    std::vector<w::Id> generations;
    sealedKeys.reserve(active.sources.size());generations.reserve(active.sources.size());
    w::Id prior{};
    for(const auto& lease:active.sources) {
        if(!lease || lease->owner()!=wanted.owner || lease->seal().project!=wanted.editor.project ||
           lease->identity().stamp.take<=prior || !lease->identity().exactLease)return {};
        prior=lease->identity().stamp.take;
        sealedKeys.push_back(lease->seal().take);generations.push_back(lease->identity().exactLease);
    }
    std::ranges::sort(sealedKeys);std::ranges::sort(generations);
    if(std::ranges::adjacent_find(sealedKeys)!=sealedKeys.end() ||
       std::ranges::adjacent_find(generations)!=generations.end())return {};
    for(const auto& lease:active.sources) {
        const Lease::OperationCurrent current=[wanted,editor=active.editor,lease,&observe] {
            const auto now=observe();
            return sameWindow(wanted,now) && now.editor==editor &&
                   std::ranges::find(now.sources,lease)!=now.sources.end();
        };
        if(!lease->available(current,stop))continue; // missing: codec rejects any clip bound to that source
        out.wet.push_back({lease->identity(),
            [lease,current](w::Frame at,std::span<float> l,std::span<float> r,std::stop_token token) {
                return lease->read(at,l,r,current,token);
            }});
    }
    return out;
}
} // namespace detail

[[nodiscard]] inline w::Preview preview(const w::Window& chosen,const ObserveActive& observe,
                                        std::stop_token stop={}) noexcept try {
    return w::preview(chosen,[&] {return detail::ports(chosen,observe,stop);},stop);
} catch(...) {return {w::Status::storageUnavailable};}

// Optional final worker freshness check before a delivered preview is used.
// UI still checks its own scope when applying an asynchronous worker message.
[[nodiscard]] inline bool current(const w::Authority& prior,const ObserveActive& observe,
                                  std::stop_token stop={}) noexcept try {
    return !stop.stop_requested() && prior.current(detail::ports(prior.window,observe,stop)) && !stop.stop_requested();
} catch(...) {return false;}

template<class Output>
[[nodiscard]] inline w::Saved saveSelectionThrough(const w::ExportIntent& request,const ObserveExport& observe,
                                                   Output& destination,std::stop_token stop) noexcept try {
    const ObserveActive scheduled=[&] {
        if(!observe)return Active{};
        auto now=observe();
        return now.choice==request.choice ? std::move(now.work):Active{};
    };
    return w::detail::saveSelectionThrough(request,[&] {
        if(!observe)return w::ExportObservation{};
        auto now=observe();
        if(now.choice!=request.choice)return w::ExportObservation{};
        return w::ExportObservation{now.choice,detail::ports(request.choice.window,scheduled,stop)};
    },destination,stop);
} catch(...) {return {w::Status::storageUnavailable,{w::io::SaveStatus::failed,{},{},0.}};}

[[nodiscard]] inline w::Saved saveSelection(const w::ExportIntent& request,const ObserveExport& observe,
                                            std::stop_token stop={}) noexcept {
    w::detail::PathOutput destination(request.choice);
    return saveSelectionThrough(request,observe,destination,stop);
}
#else
inline constexpr bool supported=false;
#endif
} // namespace voxgleam::desktop::timeline_native_wet_host
