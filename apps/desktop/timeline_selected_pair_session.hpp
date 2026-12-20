// SPDX-License-Identifier: MIT
// One selected-pair catalog and editor per explicit linked-edit workspace.
#pragma once
#include "apps/desktop/timeline_clip_edit_intents.hpp"
#include "core/recording/paired_take_receipt_gate.hpp"
#include <atomic>
#include <mutex>
#if defined(VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW) && VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW
#include "apps/desktop/timeline_workbench_native_media.hpp"
#include "apps/timeline-audition-preview/pinned_wet_destination.hpp"
#endif

#if (defined(__linux__) && defined(SYS_renameat2)) || \
    (defined(__APPLE__) && defined(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES) && \
     defined(IOPOL_MATERIALIZE_DATALESS_FILES_OFF) && defined(SF_DATALESS))
namespace voxgleam::desktop::timeline_selected_pair_session {
namespace act=timeline_project_actions;
namespace edit=timeline_clip_edit;
namespace g=recording::paired_take_receipt_gate;
namespace r=g::receipt;
using Id=timeline::Id;
#if defined(VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW) && VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW
namespace audition=timeline_workbench_audition_session;
namespace native=timeline_native_wet_host;
namespace wet_export=timeline_audition_preview::wet_export;
#endif

class Owner final {
public:
    struct Snapshot {
        act::View view;
        std::size_t confirmed{};
        std::vector<timeline::Clip> clips;
        unsigned rate{};
        bool canUndo{};
    };
    // Trusted receipt gate, not receipt parsing, supplies the fields. The
    // callback keeps an exact approved native lease and independent catalog
    // alive, and must revalidate the exact pair without searching for files.
    using AtWorker=std::function<bool(std::stop_token)>;
    struct Acceptance {
        g::Selection selection;
        r::Fields sealed;
        AtWorker stillSelected;
    };
    enum class Install { accepted, duplicate, cancelled, changed, busy, tooMany, invalid };

    Owner(r::Key project,Id workspaceOwner) noexcept : project_(project),owner_(workspaceOwner) {
        publish();
    }
    Owner(const Owner&)=delete;
    Owner& operator=(const Owner&)=delete;
    ~Owner(){retire();}

    [[nodiscard]] Snapshot snapshot() const {
        const auto c=readVisible();
        return c && !closed_.load() ? *c : Snapshot{};
    }
    [[nodiscard]] Id ownerGeneration() const noexcept {return owner_;}
    [[nodiscard]] bool live() const noexcept {
        return owner_ && r::detail::nonzero(project_) && !closed_.load();
    }
    // This stop source is independent of individual chooser tickets. A
    // second selection must not quietly ungrant an approved first source.
    void retire() noexcept {closed_.store(true);lifetime_.request_stop();}
    [[nodiscard]] std::stop_token lifetime() const noexcept {return lifetime_.get_token();}

    [[nodiscard]] std::optional<g::Scope> scope(Id chooser) const {
        const auto c=readVisible();
        if(!c || !live() || !chooser || c->view.project!=project_ || !c->view.instance || !c->view.media) return {};
        return g::Scope{project_,owner_,chooser,c->view.media};
    }

    // The controller calls once on its serial/UI owner with the exact
    // pending native chooser scope. Gate adoption is a prerequisite.
    [[nodiscard]] Install install(const g::Scope& expected,Acceptance acceptance) noexcept try {
        if(!live()) return Install::cancelled;
        std::unique_lock lock(serial_,std::try_to_lock);
        if(!lock.owns_lock()) return Install::busy;
        if(!live()) return Install::cancelled;
        return installLocked(expected,std::move(acceptance));
    } catch(...) {return Install::invalid;}

#if defined(VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW) && VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW
    // The true Workbench worker consumes the same chosen Prepared; there is
    // no second adoption, reconstructed receipt, or independently minted UI
    // token. Take IDs keep the editor's stable source mapping. Lease IDs and
    // stop states are fresh for each independently confirmed exact choice.
    [[nodiscard]] Install installNative(const g::Scope& expected,native::n::Prepared prepared,
            std::shared_ptr<const native::n::nc::Store> catalog,std::stop_token chooserStop) noexcept try {
        if(!live() || chooserStop.stop_requested())return Install::cancelled;
        if(!chooserStop.stop_possible())return Install::invalid;
        std::scoped_lock lock(serial_);
        const auto chosen=prepared.selection();
        if(!live() || chooserStop.stop_requested())return Install::cancelled;
        if(!catalog || expected.project!=project_ || expected.owner!=owner_ || !expected.chooser ||
           expected.catalog!=media_ || chosen.scope!=expected || chosen.handoff!=expected.chooser)
            return Install::invalid;
        const auto prior=std::ranges::find(sources_,prepared.take(),[](const Source& s){return s.seal.take;});
        const bool seen=prior!=sources_.end();
        if(leaseThrough_==limit || media_==limit ||
           (!seen && (nextTake_==limit || sources_.size()>=timeline::maxSources)))return Install::tooMany;
        // Consume this exact lease ordinal even if native adoption is later
        // interrupted or fails reobservation; it cannot be replayed anew.
        const auto leaseId=++leaseThrough_;
        const auto take=seen?prior->id:nextTake_+1;
        auto grant=std::make_shared<RuntimeGrant>(lifetime());
        auto admission=std::make_shared<Admission>();
        const auto selected=[expected,chooserStop,life=grant->stop.get_token(),admission]
                            (const g::Scope& scope,Id handoff) {
            return scope==expected && handoff==expected.chooser && !life.stop_requested() &&
                   (admission->published.load(std::memory_order_acquire) || !chooserStop.stop_requested());
        };
        grant->lease=native::Lease::adopt(std::move(prepared),catalog,expected.catalog,take,leaseId,
                                         selected,chooserStop);
        if(!grant->lease || !live() || chooserStop.stop_requested() || grant->stop.stop_requested())
            return chooserStop.stop_requested() || !live()?Install::cancelled:Install::invalid;
        const auto lease=grant->lease;
        auto current=[lease,stop=grant->stop.get_token()](std::stop_token operation) {
            return lease->available([stop]{return !stop.stop_requested();},operation);
        };
        admission->published.store(true,std::memory_order_release);
        return installLocked(expected,{chosen,lease->seal(),std::move(current)},std::move(grant));
    } catch(...) {return Install::invalid;}

    [[nodiscard]] audition::Project auditionProject() const noexcept try {
        const auto visible=readVisible();
        if(!live() || !visible)return {};
        return {visible->view,owner_,visible->rate,extent(visible->clips)};
    } catch(...) {return {};}

    // The operator runs inside the actual project's serial lock. No Editor
    // pointer enters a GUI operation, no pending job can change it under
    // native reads, and the read-only preview cannot choose a new source.
    // Authority carries only a comparison identity after this call.
    [[nodiscard]] static audition::MediaPorts auditionMedia(std::shared_ptr<Owner> owner) {
        if(!owner)return {};
        return {
            [owner](const audition::w::Window& w,const audition::WindowNow& window,std::stop_token stop) {
                std::scoped_lock lock(owner->serial_);
                return audition::nativeMedia([&]{return owner->nativeSourcesLocked();}).render(w,window,stop);
            },
            [owner](const audition::w::Authority& proof,const audition::WindowNow& window,std::stop_token stop) {
                std::scoped_lock lock(owner->serial_);
                return audition::nativeMedia([&]{return owner->nativeSourcesLocked();}).prove(proof,window,stop);
            }
        };
    }

    using WriteWet=std::function<audition::w::Saved(const audition::w::Window&,const wet_export::Picked&,
        const std::function<bool()>&,wet_export::Gate,std::stop_token)>;
    [[nodiscard]] static WriteWet wetExport(std::shared_ptr<Owner> owner) {
        return [owner=std::move(owner)](const audition::w::Window& window,const wet_export::Picked& picked,
                const std::function<bool()>& liveIntent,wet_export::Gate gate,std::stop_token stop) {
            using namespace wet_export;
            if(!owner || !liveIntent || !gate || !stop.stop_possible())return rejected(S::stale);
            std::scoped_lock lock(owner->serial_);
            if(stop.stop_requested())return rejected(S::cancelled);
#if defined(__APPLE__)
            const app::suggestion_file::detail::NoMaterialize noHydration;
            if(!noHydration.ready)return rejected(S::invalidDestination);
#endif
            if(!picked.current())return rejected(stop.stop_requested()?S::cancelled:S::invalidDestination);
            const audition::w::ExportChoice choice{window,picked.metadata()};
            Transaction transaction(picked,std::move(gate));
            const audition::NativeNow source=[&]{return owner->nativeSourcesLocked();};
            const audition::WindowNow wanted=[&]()->std::optional<audition::w::Window>{
                if(stop.stop_requested() || !liveIntent() || !picked.current())return {};
                return window;
            };
            return native::saveSelectionThrough({choice,true},[&]()->native::ExportActive {
                const auto active=audition::detail::active(source,wanted);
                return active.editor?native::ExportActive{choice,active}:native::ExportActive{};
            },transaction,stop);
        };
    }
#endif

    // All native proof/capture metadata checks take place here, on a
    // worker. A newer editor, retired owner, or stopped job cannot publish
    // on the old scope. Owner/UI never waits on this mutex.
    [[nodiscard]] act::s::Result storage(act::Ticket t,act::Work work) noexcept try {
        std::scoped_lock lock(serial_);
        if(!live() || t.stop.stop_requested()) return {act::s::Status::cancelled,{},{}};
        return std::move(work).run([&]() -> act::Observation {
            if(!live() || t.stop.stop_requested()) return {};
            act::Observation result{view(),{},editor_?&*editor_:nullptr};
            // No supposedly selected sources are manufactured from the
            // file contents. Omit expired leases rather than replacing them.
            for(const auto& item:sources_) {
                if(!live() || t.stop.stop_requested()) return {};
                if(item.current(t.stop)) result.selectedSources.push_back(item.binding());
            }
            return result;
        });
    } catch(...) {return {act::s::Status::io,{},{}};}

    // Serial worker only. Native provenance rechecks can touch disk; the
    // Workbench click only queues this command, never waits or does that I/O.
    [[nodiscard]] timeline::Status editClips(const edit::Intent& intent) noexcept try {
        using S=timeline::Status;
        const auto stop=lifetime_.get_token();
        std::scoped_lock lock(serial_);
        if(!live() || stop.stop_requested() || !editor_ || intent.owner!=owner_ || intent.view!=view())return S::staleRevision;

        // Reserve the entire bounded projection before changing the Editor.
        // After commit, copying its trivial Clip values cannot allocate.
        auto next=std::make_shared<Snapshot>();
        next->clips.reserve(timeline::maxClips);
        std::vector<timeline::SourceStamp> stamps;
        stamps.reserve(sources_.size());
        for(const auto& item:sources_) {
            if(stop.stop_requested())return S::staleRevision;
            try {if(item.current(stop))stamps.push_back(item.binding().current);}
            catch(...) {return S::sourceUnavailable;}
        }
        if(!live() || stop.stop_requested())return S::staleRevision;
        const auto result=edit::applyChecked(intent,view(),owner_,*editor_,stamps);
        if(result!=S::ok)return result;
        next->view=view();next->confirmed=sources_.size();
        next->rate=editor_->rate();next->canUndo=editor_->undoDepth()!=0;
        for(const auto& clip:editor_->clips())next->clips.push_back(clip);
        setVisible(std::move(next));
        return result;
    } catch(...) {return timeline::Status::limit;}

    // Atomic from the owner's point of view. Finish a matched PilotPanel
    // open first. Ordinary material selection never changes the editor.
    [[nodiscard]] bool adopt(const act::View& seen,timeline::Editor replacement) noexcept try {
        std::unique_lock lock(serial_,std::try_to_lock);
        if(!lock.owns_lock() || !live() || seen!=view() || editorInstance_==limit) return false;
        auto next=makeSnapshot(media_,editorInstance_+1,&replacement,sources_.size());
        editor_=std::move(replacement);
        ++editorInstance_;setVisible(std::move(next));
        return true;
    } catch(...) {return false;}

    // An explicit New-from-take command can seed an editor. The controller
    // does not call this on media selection or on workspace construction.
    [[nodiscard]] bool newFromOnlySource() noexcept try {
        std::unique_lock lock(serial_,std::try_to_lock);
        if(!lock.owns_lock() || !live() || editor_ || sources_.size()!=1 ||
           editorInstance_==limit) return false;
        const auto stamp=sources_[0].binding().current;
        const std::array stamps{stamp};
        const std::array clips{timeline::Clip{1,stamp,{0,stamp.frames},0}};
        auto draft=timeline::Editor::create(stamp.rate,clips,stamps);
        if(!draft) return false;
        auto next=makeSnapshot(media_,editorInstance_+1,&*draft,sources_.size());
        editor_=std::move(*draft);++editorInstance_;setVisible(std::move(next));return true;
    } catch(...) {return false;}

private:
#if defined(VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW) && VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW
    struct Admission {std::atomic_bool published{};};
    struct RuntimeGrant {
        struct StopFromOwner {
            std::stop_source exact;
            void operator()() noexcept {exact.request_stop();}
        };
        explicit RuntimeGrant(std::stop_token owner):parent(owner,StopFromOwner{stop}) {}
        ~RuntimeGrant(){stop.request_stop();}
        std::stop_source stop;
        std::stop_callback<StopFromOwner> parent;
        native::Lease::Handle lease;
    };
    [[nodiscard]] static audition::w::Range extent(std::span<const timeline::Clip> clips) noexcept {
        // Ordered canonical Editor clips, intervals already checked for overflow.
        return clips.empty()?audition::w::Range{}:
            audition::w::Range{clips.front().timelineBegin,timeline::detail::placement(clips.back()).end};
    }
    [[nodiscard]] audition::NativeSources nativeSourcesLocked() const {
        if(!live() || !editor_)return {};
        audition::NativeSources out{{view(),owner_,editor_->rate(),extent(editor_->clips())},&*editor_,{}};
        out.selected.reserve(sources_.size());
        for(const auto& item:sources_)
            if(item.native && !item.native->stop.stop_requested())
                out.selected.push_back({item.native->lease,item.native->stop.get_token()});
        return out;
    }
#endif
    struct Source {
        r::Fields seal;
        g::Objects objects;
        Id id{};
        AtWorker current;
#if defined(VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW) && VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW
        std::shared_ptr<RuntimeGrant> native;
#endif
        [[nodiscard]] act::s::d::Binding binding() const noexcept {
            return {seal.take,seal.incarnation,seal.rawPcm,seal.wetPcm,{id,seal.incarnation,seal.rate,seal.firstFrame,seal.frames}};
        }
    };
    [[nodiscard]] Install installLocked(const g::Scope& expected,Acceptance acceptance
#if defined(VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW) && VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW
                                        ,std::shared_ptr<RuntimeGrant> grant={}
#endif
                                        ) {
        if(!live())return Install::cancelled;
        if(expected.project!=project_ || expected.owner!=owner_ || !expected.chooser ||
           expected.catalog!=media_ || acceptance.selection.scope!=expected ||
           acceptance.selection.handoff!=expected.chooser || !acceptance.selection.explicitComplete ||
           !acceptance.selection.rawReadOnly || !acceptance.selection.wetReadOnly ||
           !acceptance.stillSelected || acceptance.sealed.project!=project_ ||
           !r::detail::valid(acceptance.sealed)) return Install::invalid;
        auto prior=std::ranges::find(sources_,acceptance.sealed.take,[](const Source& s){return s.seal.take;});
        if(prior!=sources_.end()) {
            if(prior->seal!=acceptance.sealed || prior->objects!=acceptance.selection.objects) return Install::changed;
            if(media_==limit) return Install::tooMany;
            auto next=makeSnapshot(media_+1,editorInstance_,editor_?&*editor_:nullptr,sources_.size());
#if defined(VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW) && VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW
            if(prior->native && !grant)return Install::invalid;
            if(prior->native)prior->native->stop.request_stop();
            prior->native=std::move(grant);
#endif
            prior->current=std::move(acceptance.stillSelected);
            ++media_;
            setVisible(std::move(next));
            return Install::duplicate;
        }
        if(sources_.size()>=timeline::maxSources || nextTake_==limit || media_==limit) return Install::tooMany;
        auto next=makeSnapshot(media_+1,editorInstance_,editor_?&*editor_:nullptr,sources_.size()+1);
        sources_.push_back({acceptance.sealed,acceptance.selection.objects,++nextTake_,std::move(acceptance.stillSelected)
#if defined(VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW) && VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW
                            ,std::move(grant)
#endif
                            });
        ++media_;
        setVisible(std::move(next));
        return Install::accepted;
    }
    static constexpr Id limit=std::numeric_limits<Id>::max();
    [[nodiscard]] act::View view() const noexcept {return {project_,editorInstance_,editor_?editor_->revision():0,media_};}
    [[nodiscard]] std::shared_ptr<const Snapshot> makeSnapshot(Id media,Id instance,const timeline::Editor* e,
                                                                 std::size_t sources) const {
        std::vector<timeline::Clip> clips;
        if(e && !e->clips().empty()) clips.assign(e->clips().begin(),e->clips().end());
        return std::make_shared<const Snapshot>(Snapshot{{project_,instance,e?e->revision():0,media},sources,std::move(clips),
                                                       e?e->rate():0u,e && e->undoDepth()!=0});
    }
    void publish() noexcept try { setVisible(makeSnapshot(media_,editorInstance_,nullptr,0)); }
    catch(...) {closed_.store(true);}
    // Snapshot lock covers only copying/swapping a shared pointer; neither
    // disk I/O nor editor access occurs under it. Apple libc++ lacks the
    // C++20 atomic<shared_ptr<T>> specialization.
    [[nodiscard]] std::shared_ptr<const Snapshot> readVisible() const {
        std::scoped_lock lock(projection_);
        return visible_;
    }
    void setVisible(std::shared_ptr<const Snapshot> next) {
        std::scoped_lock lock(projection_);
        visible_.swap(next);
    }
    r::Key project_;
    Id owner_{},editorInstance_{1},media_{1},nextTake_{};
#if defined(VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW) && VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW
    Id leaseThrough_{};
#endif
    std::optional<timeline::Editor> editor_;
    std::vector<Source> sources_;
    std::stop_source lifetime_;
    std::mutex serial_;
    std::atomic<bool> closed_{};
    mutable std::mutex projection_;
    std::shared_ptr<const Snapshot> visible_;
};
}
#endif
