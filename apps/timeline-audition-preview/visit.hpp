// SPDX-License-Identifier: MIT
// The dedicated app's actual retained Workbench visit. No native I/O here.
#pragma once
#include "apps/desktop/timeline_mac_output_graph.hpp"
#include "apps/desktop/timeline_workbench_audition_session.hpp"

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
        life_.request_stop(); // propagates to exact current callback/slot
        slot_.retire();
        if(session_)session_->retireNow();
    }
    // Same short lock for metadata and completion. SDK calls and packet reads
    // never hold it. A concurrent adopter cannot unseal another mutation.
    [[nodiscard]] std::shared_ptr<void> beginMutation() noexcept try {
        auto guard=std::make_shared<Mutation>(this->shared_from_this());
        std::scoped_lock lock(mutation_);
        if(retired() || mutationSerial_==std::numeric_limits<Id>::max())return {};
        if(writers_==std::numeric_limits<unsigned>::max())return {};
        graphDirty_=true;
        ++mutationSerial_;++writers_;guard->marked=true;
        coordinator_->sealForEdit();
        return guard;
    } catch(...) {return {};}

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
    Id mutationSerial_{};
    unsigned writers_{};
    bool graphDirty_{};
    bool selectionFence_{}; // worker only; exact selection change awaiting positive drain
};
}
