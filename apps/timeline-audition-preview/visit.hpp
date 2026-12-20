// SPDX-License-Identifier: MIT
// The dedicated app's actual retained Workbench visit. No native I/O here.
#pragma once
#include "apps/desktop/timeline_mac_output_graph.hpp"
#include "apps/desktop/timeline_workbench_audition_session.hpp"
#include "apps/timeline-audition-preview/pinned_wet_destination.hpp"

namespace voxgleam::desktop::timeline_audition_preview {
namespace graph=timeline_mac_output_graph;
namespace mac=graph::native;
namespace audition=timeline_workbench_audition_session;
using audition::Id;

template<class Output>
class Visit final : public std::enable_shared_from_this<Visit<Output>> {
    struct Mutation final {
        explicit Mutation(std::shared_ptr<Visit> exact):owner(std::move(exact)) {}
        ~Mutation() {
            if(!marked)return;
            std::scoped_lock lock(owner->mutation_);
            --owner->writers_;
        }
        const std::shared_ptr<Visit> owner;
        bool marked{};
    };
public:
    using BuildOutput=std::function<std::shared_ptr<Output>(mac::Acquire)>;
    using Projection=std::function<audition::Project()>;
    struct ExportTicket {
        audition::Project project;
        audition::w::Window window;
        std::stop_token stop;
        friend bool operator==(const ExportTicket&,const ExportTicket&)=default;
    };
    using ExportWorker=std::function<audition::w::Saved(const audition::w::Window&,const wet_export::Picked&,
        const std::function<bool()>&,wet_export::Gate,std::stop_token)>;

    // The app supplies a non-reused visit number and holds exactly ONE Visit
    // through positive drain. No second active profile or implicit route.
    [[nodiscard]] static std::shared_ptr<Visit> make(Id exactAppVisit,Projection project,audition::MediaPorts media,
                                                   graph::Inventory inventory,BuildOutput build) noexcept try {
        if(!exactAppVisit || !project || !inventory || !build)return {};
        const auto initial=project();
        if(!initial.owner)return {};
        auto self=std::shared_ptr<Visit>(new Visit(exactAppVisit,std::move(project),initial,std::move(inventory)));
        const auto output=build(self->slot_.acquire());
        if(!output)return {};
        self->session_=audition::Session::make({{initial.view.project,initial.owner},0,self->project_,std::move(media),
            [selfPtr=self.get(),output](audition::r::SharedTimelineCursor& cursor) {
                const auto coordinator=selfPtr->coordinator_;
                auto route=std::make_shared<audition::r::Route>(cursor,graph::routePorts(coordinator,output));
                selfPtr->route_=route;
                return audition::TransportPorts{
                    [route,coordinator] {
                        return route->invalidated()?std::optional<audition::o::Output>{}:coordinator->selected();
                    },
                    [route](const auto& p){return route->begin(p);},
                    [route](const auto& p){return route->close(p);},
                    [coordinator]{coordinator->sealForEdit();},
                    [route,output]{return route->occupied() || output->occupied();}
                };
            }});
        return self->session_?std::move(self):std::shared_ptr<Visit>{};
    } catch(...) {return {};}

    ~Visit(){retire();}
    [[nodiscard]] auto owner() const noexcept {return session_->auditionOwner();}
    [[nodiscard]] audition::Project project() const noexcept try {return project_();}catch(...) {return {};}
    [[nodiscard]] bool retired() const noexcept {return life_.stop_requested();}
    [[nodiscard]] bool settled() const noexcept {return settled_.load(std::memory_order_acquire);}
    // Approves nothing: immutable, cheap cross-thread prevention of further
    // admission. Final native close is performed only by serialized service.
    void retire() noexcept {
        {
            std::scoped_lock lock(mutation_);
            ended_=true;
            exportStop_.request_stop();
        }
        life_.request_stop(); // propagates to exact current callback/slot
        slot_.retire();
        if(session_)session_->retireNow();
    }
    // Same short lock for metadata and completion. SDK calls and packet reads
    // never hold it. A concurrent adopter cannot unseal another mutation.
    [[nodiscard]] std::shared_ptr<void> beginMutation() noexcept try {
        auto guard=std::make_shared<Mutation>(this->shared_from_this());
        std::scoped_lock lock(mutation_);
        if(ended_ || retired() || mutationSerial_==std::numeric_limits<Id>::max())return {};
        if(writers_==std::numeric_limits<unsigned>::max())return {};
        exportStop_.request_stop(); // exact outstanding export only
        graphDirty_=true;
        ++mutationSerial_;++writers_;guard->marked=true;
        coordinator_->sealForEdit();
        return guard;
    } catch(...) {return {};}

    // Use the editable frame fields as a fresh export gesture, independently
    // of the audition selection, output grant or staged preview.
    [[nodiscard]] std::optional<ExportTicket> beginExport(const audition::Project& displayed,
                                                         audition::w::Range range) noexcept try {
        const std::scoped_lock lock(mutation_);
        constexpr auto maxRiffFrames=(std::numeric_limits<std::uint32_t>::max()-36u)/6u;
        if(ended_ || graphDirty_ || writers_ || exportBusy_ || displayed!=project() ||
           !displayed.owner || !displayed.view.instance || !displayed.view.revision || !displayed.view.media ||
           (displayed.rate!=44100 && displayed.rate!=48000) || !range.valid() ||
           !displayed.extent.valid() || range.begin<displayed.extent.begin || range.end>displayed.extent.end ||
           range.end-range.begin>maxRiffFrames || exportThrough_==std::numeric_limits<Id>::max())return {};
        exportStop_.request_stop();
        exportStop_=std::stop_source{};
        exactExport_=ExportTicket{displayed,{displayed.view,displayed.owner,++exportThrough_,range},
                                  exportStop_.get_token()};
        exportUsed_=false;
        return exactExport_;
    } catch(...) {return {};}
    void cancelExport(const ExportTicket& t) noexcept {
        const std::scoped_lock lock(mutation_);
        if(exactExport_==t)exportStop_.request_stop();
    }

    // Remaining methods use the single project serial executor.
    [[nodiscard]] bool enter() noexcept {
        if(retired() || !session_->enter(true))return false;
        service();return true;
    }
    void service(bool explicitlyRetry=false) noexcept {
        if(!session_ || !route_)return;
        route_->revalidate();
        if(retired()) {
            settled_.store(session_->settle(explicitlyRetry),std::memory_order_release);
            return;
        }
        const auto observed=project();
        coordinator_->projectRate(observed.rate);
        Id finished{};
        {
            std::scoped_lock lock(mutation_);
            if(graphDirty_ && !writers_)finished=mutationSerial_;
        }
        if(finished) {
            // Always scrap the old selection, even if the requested mutation
            // was safely rejected without changing the visible revision.
            session_->beforeProjectChange();
            if(explicitlyRetry)(void)session_->settle(true);
            const auto same=project()==observed;
            std::scoped_lock lock(mutation_);
            if(same && !writers_ && mutationSerial_==finished && coordinator_->resumeAfterEdit())
                graphDirty_=false;
        } else {
            if(explicitlyRetry)(void)session_->settle(true);
            else session_->service();
            if(selectionFence_) {
                const std::scoped_lock lock(mutation_);
                if(!graphDirty_ && !writers_ && coordinator_->resumeAfterEdit())selectionFence_=false;
            }
        }
    }
    [[nodiscard]] bool chooseRange(const audition::Choose& selected) noexcept {
        service();
        {
            const std::scoped_lock lock(mutation_);
            if(retired() || graphDirty_ || writers_)return false;
        }
        const auto accepted=session_->choose(selected);
        if(!accepted)return false; // invalid/stale selection may not seek or play
        {
            std::scoped_lock lock(mutation_);
            selectionFence_=graphDirty_ || writers_ || !coordinator_->resumeAfterEdit();
        }
        session_->service();
        return true;
    }
    [[nodiscard]] audition::w::Saved saveWet(const ExportTicket& ticket,const ExportWorker& worker,
                                             const std::shared_ptr<const wet_export::Picked>& picked) noexcept try {
        using namespace wet_export;
        // A long worker must not block Pause/Stop on the same executor.
        const bool occupied=route_->occupied();
        {
            const std::scoped_lock lock(mutation_);
            if(!exportCurrent(ticket) || exportUsed_)return rejected(S::stale);
            exportUsed_=true; // a refusal, wrong chooser or collision also consumes the grant
            if(occupied || !worker)return rejected(S::failed);
            if(!picked || !picked->forTicket(ticket.stop) || picked->metadata().chooserRevision!=ticket.window.selection)
                return rejected(S::invalidDestination);
            exportBusy_=true;
        }
        struct Finish {
            Visit& visit;
            ~Finish() {const std::scoped_lock lock(visit.mutation_);visit.exportBusy_=false;}
        } finish{*this};
        return worker(ticket.window,*picked,[&] {
            const std::scoped_lock lock(mutation_);
            return exportCurrent(ticket);
        },[&](const Commit& commit) {
            // Only final folder/stage rechecks and descriptor-relative
            // publish here; no source scan, copying or wait on a worker.
            // Order the atomic rename against a newer
            // choice, edit, Back/hide/quit and explicit cancel.
            const std::scoped_lock lock(mutation_);
            return exportCurrent(ticket)?commit():S::stale;
        },ticket.stop);
    } catch(...) {return wet_export::rejected(wet_export::S::failed);}

    [[nodiscard]] graph::Menu review(graph::Review request,std::stop_token stop={}) noexcept {
        service();
        return retired()?graph::Menu{}:coordinator_->review(request,true,stop);
    }
    [[nodiscard]] bool chooseOutput(graph::RowKey key) noexcept {
        if(retired())return false;
        const auto chosen=coordinator_->choose(key,true);service();return chosen;
    }
    void dismissOutput() noexcept {coordinator_->dismiss();}
private:
    [[nodiscard]] bool exportCurrent(const ExportTicket& t) const noexcept {
        return !ended_ && !writers_ && !graphDirty_ && exactExport_==t &&
               !t.stop.stop_requested() && project()==t.project;
    }
    Visit(Id appVisit,Projection project,const audition::Project& p,graph::Inventory inventory)
        :project_(std::move(project)),
         coordinator_(std::make_shared<graph::Coordinator>(
             audition::r::Graph{appVisit,appVisit,p.owner,life_.get_token()},p.rate,std::move(inventory))),
         slot_(coordinator_->graph(),graph::processGuard(coordinator_)) {}
    const Projection project_;
    std::stop_source life_;
    const std::shared_ptr<graph::Coordinator> coordinator_;
    graph::slot::Bridge slot_;
    std::shared_ptr<audition::r::Route> route_;
    std::shared_ptr<audition::Session> session_;
    std::atomic_bool settled_{};
    std::mutex mutation_;
    std::stop_source exportStop_;
    std::optional<ExportTicket> exactExport_;
    Id exportThrough_{};
    bool exportUsed_{},exportBusy_{},ended_{};
    Id mutationSerial_{};
    unsigned writers_{};
    bool graphDirty_{};
    bool selectionFence_{}; // worker only; exact selection change awaiting positive drain
};
}
