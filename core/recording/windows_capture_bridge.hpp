#pragma once
#include "core/recording/raw_capture_workflow.hpp"
#include "core/recording/windows_capture_selector.hpp"
#include "core/recording/windows_input_handoff.hpp"
#include <chrono>
#include <condition_variable>
#include <thread>

namespace voxgleam::recording::windows_capture {
namespace ui=capture_workflow;
namespace sel=windows_capture_selector;
namespace ho=windows_input_handoff;
namespace in=windows_input_transport;
namespace fs=std::filesystem;
using ui::Id;

struct Backend {
    struct Delivered {
        ho::Lease lease;  // must outlive the port's reference to its access relay
        std::unique_ptr<in::Port> port;
    };
    struct Worker {
        virtual ~Worker()=default;
        // Entire Worker and Delivered lifetime on this same native owner
        // thread. Production worker must hold an MTA and use exact one-use
        // takeForExplicitStart; no pre-open from names or MMDevice ids.
        virtual std::optional<Delivered> take(const std::shared_ptr<ho::Broker>&,Id) noexcept=0;
        // Optional retained-client review and later Start, called on one
        // persistent worker. Default implementations deny the native path.
        virtual std::optional<ho::FormatReview> review(const std::shared_ptr<ho::Broker>&,
                                                        Id,ho::ReviewAction) noexcept {return {};}
        virtual std::optional<Delivered> takeReviewed(const std::shared_ptr<ho::Broker>&,
                                      Id,ho::ReviewAction,Id,unsigned) noexcept {return {};}
        // Arm a native pre-Initialize guard on the exact adopted port,
        // before any Inspect. Control outlives this port on the worker.
        virtual bool bindReviewedMix(in::Port&,const ho::ReviewFormat&,
                                     const ho::Lease&,const in::Control&) noexcept {return false;}
        // Attest the exact descriptor cached by this Port's preceding
        // inspect() that its following Prepare will consume, including mask.
        // A reviewed GIT loan alone doesn't prove a *later* descriptor.
        // Must not query or activate a new/default client.
        virtual std::optional<ho::ReviewFormat> preparedMix(in::Port&) noexcept {return {};}
    };
    virtual ~Backend()=default;
    virtual sel::Read read(const sel::Refresh&)=0;
    // Pre-reviewed facts of this exact scoped capture interface, never a
    // sample-rate default or friendly-name join. No audio here. Return {}
    // if the host does not have format evidence; the bridge won't admit it.
    virtual wasapi_raw::NativeFormat shape(const mic_activation::Target&) noexcept=0;
    virtual bool request(const std::shared_ptr<ho::Broker>&,Id) noexcept=0;
    virtual std::unique_ptr<Worker> ownerThread() noexcept=0;
};

// Capture enumeration only. No permission prompts, graph/transport calls or
// callback to Bridge. A supplied reader lives through its last worker read.
class RefreshReader {
public:
    virtual ~RefreshReader()=default;
    virtual sel::Read read(const sel::Refresh&)=0; // dedicated worker, claim the exact ticket once
};
#ifdef _WIN32
class NativeRefreshReader final : public RefreshReader {
public:
    sel::Read read(const sel::Refresh& ticket) override {
        return sel::readNativeAfterRefresh(ticket); // initializes its own WinRT MTA
    }
};
#endif

class RefreshWork {
public:
    virtual ~RefreshWork()=default;
    // The executor calls read off-owner, then retires the work once its
    // native call and executor lease are both complete.
    virtual void read() noexcept=0;
    virtual void retired() noexcept=0;
};
class RefreshExecutor {
public:
    virtual ~RefreshExecutor()=default;
    // False means no work was queued. Neither callback may run inline.
    [[nodiscard]] virtual bool submit(std::shared_ptr<RefreshWork>) noexcept=0;
};
#ifdef _WIN32
// Process-wide single-slot Windows thread-pool executor. No capture authority.
[[nodiscard]] std::shared_ptr<RefreshExecutor> systemRefreshExecutor();
#endif
struct RefreshPorts {
    std::shared_ptr<RefreshReader> reader;
    std::shared_ptr<RefreshExecutor> executor;
};

struct InputRow { Id catalog{},object{}; std::string name; unsigned channels{},rate{}; };
enum class RefreshState { idle, reading, retiring };
enum class Issue { none, inputListUnavailable, exactFormatUnavailable, inputChanged };
enum class Mode { legacy, retainedReviewCandidate };

class Bridge final {
public:
    struct TransportLease {
        virtual ~TransportLease()=default;
        // Can be read by the dedicated capture owner. True only for this
        // current exclusive Workbench registration; object retains it.
        virtual bool current() const noexcept=0;
    };
    using Lease=std::shared_ptr<const TransportLease>;
    Bridge(std::shared_ptr<Backend> sdk,std::shared_ptr<ho::CookieOwner> cookies,
           std::shared_ptr<ho::PermissionSource> trusted,bool enable=false,Mode mode=Mode::legacy,
           RefreshPorts refreshPorts={})
        : sdk_(std::move(sdk)),refreshPorts_(std::move(refreshPorts)),
          broker_(std::make_shared<ho::Broker>(cookies,trusted,enable,mode==Mode::retainedReviewCandidate?
                                                                        ho::ReviewMode::required:ho::ReviewMode::disabled)),
          workflow_(ui::Platform::windows,enable && sdk_ && cookies && trusted), mode_(mode) {}
    Bridge(const Bridge&)=delete;
    Bridge& operator=(const Bridge&)=delete;
    ~Bridge() {
        abandonRefresh(); // invalidate read authority before teardown begins
        try { leave(); } catch (...) {}
    }

    [[nodiscard]] bool mayLeave() const noexcept {
        return !job_ && !reviewWorker_ && broker_->phase()==ho::Phase::idle;
    }
    void appear() {
        if (!mayLeave() || visible_) return;
        workflow_.appear(); visible_=workflow_.view().next!=ui::Need::hidden;
        bump();
    }
    void leave() {
        visible_=false;
        (void)workflow_.disappear();
        abandonRefresh();
        selector_.invalidate();
        preferred_.clear();
        invalidate();
        tick();
    }
    [[nodiscard]] Issue lastIssue() const noexcept { return issue_; }
    [[nodiscard]] ui::View view() const {
        auto v=workflow_.view();
        if (!visible_) return v;
        v.version=version_;
        const auto phase=broker_->phase();
        if (phase!=ho::Phase::idle && phase!=ho::Phase::ready && phase!=ho::Phase::reviewed && !job_) {
            v.permission=ui::PermissionAction::waiting;
            v.mayChooseInput=v.mayChooseFolder=v.mayStart=false;
        } else if (phase==ho::Phase::idle && selected_ && selected_->active() && !job_) {
            // Deliberate action on this selected interface only. This is
            // not Windows Settings or a generic privacy status check.
            v.permission=ui::PermissionAction::askSystem;
        }
        if (reviewedMode()) {
            if (phase!=ho::Phase::reviewed || !review_ || !chosenChannel_) v.mayStart=false;
        } else if (phase!=ho::Phase::ready) v.mayStart=false;
        if(!allowed_) v.mayStart=false;
        if(refreshTask_) {
            v.permission=ui::PermissionAction::none;
            v.mayChooseInput=v.mayChooseFolder=v.mayStart=false;
        }
        return v;
    }

    // Synchronous compatibility path. Hosts with the dedicated reader never
    // call the blocking backend from this path, including on failure.
    [[nodiscard]] std::vector<InputRow> refresh(bool pressed) {
        if (refreshPorts_.reader || refreshPorts_.executor || !pressed || !canRefresh()) return {};
        const auto ticket=beginRefresh();
        if (!ticket) return {};
        acceptRefresh(*ticket,sdk_->read(*ticket));
        return preferred_;
    }
    // Both actions run on the presentation owner. tick() alone accepts the
    // worker's exact ticket; leaving does not wait on WinRT or join a thread.
    [[nodiscard]] bool requestRefresh(Id seen,bool pressed) {
        // The legacy path rechecks device format on this owner. Restrict
        // background refresh to the profile that only lists exact identities.
        if (!reviewedMode() || !refreshPorts_.reader || !refreshPorts_.executor ||
            !pressed || !current(seen) || !canRefresh()) return false;
        try {
            const auto ticket=beginRefresh();
            if (!ticket) return false;
            auto work=std::make_shared<RefreshTask>(*ticket,refreshPorts_.reader);
            refreshTask_=work;
            if (refreshPorts_.executor->submit(std::move(work))) return true;
        } catch (...) {}
        refreshTask_.reset();
        selector_.invalidate();
        issue_=Issue::inputListUnavailable;
        bump();
        return false;
    }
    [[nodiscard]] RefreshState refreshState() const noexcept {
        if (!refreshTask_) return RefreshState::idle;
        return refreshTask_->ticket.active()?RefreshState::reading:RefreshState::retiring;
    }
    [[nodiscard]] bool cancelRefresh(Id seen,bool pressed) noexcept {
        if (!pressed || !current(seen) || refreshState()!=RefreshState::reading) return false;
        abandonRefresh();
        return true;
    }
    // Owner-thread UI snapshot; never enumerates or silently selects a device.
    [[nodiscard]] std::vector<InputRow> inputRows() const {
        return visible_ ? preferred_ : std::vector<InputRow>{};
    }
    bool choose(Id seen,Id registry,Id slot,unsigned channel) {
        if (reviewedMode() || !current(seen) || job_ || broker_->phase()!=ho::Phase::idle ||
            incarnation_==std::numeric_limits<Id>::max()) return false;
        const auto row=std::find_if(preferred_.begin(),preferred_.end(),[&](const auto& r) {
            return r.catalog==registry && r.object==slot;
        });
        if (row==preferred_.end()) return false;
        auto target=selector_.choose(registry,slot);
        if (!target) return false;
        const auto fmt=sdk_->shape(*target);
        if (!usable(fmt) || channel>=fmt.channels) {issue_=Issue::exactFormatUnavailable; return false;}
        if (row->channels!=fmt.channels || row->rate!=fmt.rate) {issue_=Issue::inputChanged; return false;}
        issue_=Issue::none;
        const raw_input::Choice next{slot,++incarnation_,registry,fmt.rate,fmt.channels,channel};
        if (!workflow_.chooseInput(workflow_.view().version,{next,true,false,true})) return false;
        selected_=std::move(target); choice_=next; bump();
        return true;
    }
    // Optional future UI: select *identity*, then authorize, review format,
    // confirm a channel, and finally Start. The old Host requires channels
    // up front; it deliberately cannot drive this mode unchanged.
    bool chooseExact(Id seen,Id registry,Id slot,bool pressed) {
        if(!reviewedMode() || !pressed || !current(seen) || job_ || reviewWorker_ ||
           broker_->phase()!=ho::Phase::idle || incarnation_==std::numeric_limits<Id>::max() ||
           std::none_of(preferred_.begin(),preferred_.end(),[&](const auto& r) {
               return r.catalog==registry && r.object==slot;
           })) return false;
        auto target=selector_.choose(registry,slot);
        if(!target) return false;
        selected_=std::move(target);
        choice_={slot,++incarnation_,registry,0,0,0}; // no inferred channel or sample rate
        bump(); return true;
    }
    [[nodiscard]] std::optional<InputRow> selectedUnformattedRow() const {
        if(!reviewedMode() || !visible_ || !selected_ || !selected_->active()) return {};
        for(const auto& row:preferred_)
            if(row.catalog==choice_.catalog && row.object==choice_.input) return row;
        return {};
    }
    [[nodiscard]] bool mayReview() const noexcept {
        return reviewedMode() && visible_ && !job_ && !reviewWorker_ && selected_ && selected_->active() &&
            offer_ && allowed_ && broker_->phase()==ho::Phase::ready && fresh(*offer_);
    }
    bool reviewFormat(Id seen,bool pressed) {
        if(!current(seen) || !pressed || !mayReview()) return false;
        const auto gesture=nextGesture();
        if(!gesture) return false;
        auto work=std::make_shared<ReviewWorker>(sdk_,broker_,*offer_,ho::ReviewAction{gesture,seen,true});
        reviewWorker_=work; bump();
        try {std::thread([work]{work->run();}).detach();}
        catch (...) {work->done.store(true); revoke(); return false;}
        return true;
    }
    [[nodiscard]] std::optional<ho::ReviewFormat> verifiedFormat() const noexcept {
        return review_ && visible_ && !job_ && offer_ && broker_->phase()==ho::Phase::reviewed &&
            fresh(*offer_)?std::optional{review_->format}:std::nullopt;
    }
    bool confirmChannel(Id seen,std::optional<unsigned> channel,bool pressed) {
        if(!current(seen) || !pressed || !channel) return false;
        const auto format=verifiedFormat();
        if(!format || *channel>=format->channels) return false;
        auto next=choice_;
        next.channels=format->channels; next.rate=format->rate; next.monoChannel=*channel;
        if(!workflow_.chooseInput(workflow_.view().version,{next,true,true,true})) return false;
        choice_=next; chosenChannel_=channel;
        bump(); return true;
    }
    bool askPermission(Id seen,bool pressed) {
        if (!current(seen) || !pressed || job_ || reviewWorker_ || attempt_ || !matchesSelection()) return false;
        const auto id=broker_->begin(*selected_,choice_,true);
        if (!id) return false;
        attempt_=id; offer_=ho::Offer{id,*selected_,choice_}; bump();
        if (!sdk_->request(broker_,id)) {broker_->cancel(id); return false;}
        return true; // no transport operation on this action or its completion
    }

    Id chooseFolder(Id seen,bool pressed) {
        if (!current(seen)) return 0;
        const auto id=workflow_.chooseFolder(workflow_.view().version,pressed);
        if (id) bump();
        return id;
    }
    bool finishFolder(Id ticket,const fs::path& parent,bool explicitlyChosen) {
        const auto before=workflow_.view().version;
        const auto done=workflow_.finishFolder(ticket,parent,explicitlyChosen,
                                                explicitlyChosen && exactLocalParent(parent));
        if (before!=workflow_.view().version) bump();
        return done;
    }

    bool start(Id seen,bool pressed,const fs::path& path,Lease exclusive) {
        if (!current(seen) || !pressed || !view().mayStart || job_ || !exclusive ||
            !exclusive->current() || !offer_ || !matchesSelection() || !fresh(*offer_)) return false;
        const auto parent=workflow_.view().folder;
        if (!exactLocalParent(parent) || path!=path.lexically_normal() || path.parent_path()!=parent ||
            !in::detail::freshDestination(path)) return false;
        std::optional<ReviewedCommand> launch;
        if (reviewedMode()) {
            const auto format=verifiedFormat();
            if(!format || !reviewWorker_ || !review_ || !chosenChannel_) return false;
            const auto gesture=nextGesture();
            if(!gesture) return false;
            // Broker's view is the stability scope of the reviewed loan,
            // not a mutable widget revision. User freshness was checked
            // above on the current bridge view.
            launch=ReviewedCommand{{gesture,review_->view,true},review_->gesture,*chosenChannel_,*format};
        }
        auto next=std::make_shared<Job>(sdk_,broker_,*offer_,choice_,path,std::move(exclusive),allowed_,std::move(launch));
        const auto request=workflow_.record(workflow_.view().version,true,{choice_,true,true,true},
                                            {permissionSequence_,ui::Access::granted});
        if (!request) return false;
        next->intent=request->intent;
        job_=next; bump();
        try {
            if (reviewedMode()) {
                if (!reviewWorker_->dispatch(next)) {
                    revoke();
                    if(broker_->phase()==ho::Phase::idle) next->closed.store(true);
                    return false;
                }
            } else std::thread([next] {next->run();}).detach();
        } catch (...) {
            next->control.revoke(); broker_->cancel(attempt_);
            if(broker_->phase()==ho::Phase::idle) next->closed.store(true);
            return false;
        }
        return true; // pending; tick must see the exact native Start ack
    }
    bool stop(Id seen,bool pressed) {
        if (!current(seen) || !job_ || !workflow_.stop(workflow_.view().version,pressed)) return false;
        job_->control.stop(); bump();
        return true;
    }
    bool cancel(Id seen,bool pressed) {
        if (!current(seen) || !pressed) return false;
        if (!job_) {
            if (!reviewedMode() || !attempt_) return false;
            (void)workflow_.forgetInput(choice_);
            choice_.rate=choice_.channels=choice_.monoChannel=0;
            review_.reset(); chosenChannel_.reset();
        } else (void)workflow_.cancel(workflow_.view().version,true);
        revoke(); bump(); return true;
    }

    // Owner receives an authoritative endpoint-change event with the exact
    // displayed revision (or a session-wide loss). No re-enumerate/reopen.
    void remove(Id registry,Id object) {
        if (refreshState()==RefreshState::reading &&
            (!registry || registry==refreshTask_->ticket.revision())) {
            // Current enumeration may already contain the lost endpoint.
            // Ignore events from an older, explicitly identified catalog.
            abandonRefresh();
            issue_=Issue::inputChanged;
            return;
        }
        const auto matches=[&](Id epoch,Id slot) {
            return (!registry || registry==epoch) && (!object || object==slot);
        };
        const bool lostSelection=choice_.input && matches(choice_.catalog,choice_.input);
        if (!lostSelection) {
            // A headset can disappear after Refresh but before Pick. Refuse
            // its stale slot even if another selected input stays valid.
            const auto n=std::erase_if(preferred_,[&](const InputRow& row) {
                return matches(row.catalog,row.object);
            });
            if (!n) return; // stale epoch, unknown item or repeat notice
            if (!object) selector_.invalidate(); // whole catalog was lost
            bump();
            return;
        }
        selector_.invalidate();
        preferred_.clear(); issue_=Issue::inputChanged;
        invalidate();
    }

    void tick() {
        settleRefresh();
        if (!visible_ && !job_ && !attempt_ && !reviewWorker_) return;
        const auto phase=broker_->phase();
        if (phase!=lastPhase_) {lastPhase_=phase; bump();}
        if (attempt_ && offer_) {
            if (phase==ho::Phase::idle && !job_) clearGrant();
            else if (!offer_->target.active()) invalidate();
            else if (phase==ho::Phase::ready || phase==ho::Phase::reviewed) {
                const auto e=broker_->permission(*offer_);
                broker_->observe(attempt_,e);
                if (ho::verifies(*offer_,e) && (broker_->phase()==ho::Phase::ready ||
                                                broker_->phase()==ho::Phase::reviewed)) {
                    if (!allowed_) {allowed_=e.policyRevision; observe(ui::Access::granted);}
                } else observe(e.access==ho::Access::denied?ui::Access::denied:ui::Access::unknown);
            }
        }
        if (reviewWorker_ && !job_) {
            if(!visible_ || !offer_ || !fresh(reviewWorker_->authorization) ||
               !reviewWorker_->authorization.target.active()) revoke();
            if(!review_ && visible_ && offer_ && broker_->phase()==ho::Phase::reviewed && fresh(*offer_)) {
                const auto outcome=reviewWorker_->result();
                if(outcome && outcome->format.valid()) {
                    review_=outcome; chosenChannel_.reset(); bump();
                }
            }
            if(reviewWorker_->done.load()) {
                if (visible_ && !review_) {issue_=Issue::exactFormatUnavailable; bump();}
                reviewWorker_.reset();
            }
        }
        if (!job_) return;
        if (!fresh(job_->offer) || !job_->exclusive->current()) {
            observe(ui::Access::unknown);
            revoke();
        }
        if (job_->started.load() && workflow_.started(job_->intent)) bump();
        if (!job_->closed.load()) return;
        auto final=raw_input::Finished{};
        if (!job_->control.revoked() && fresh(job_->offer) && job_->exclusive->current() &&
            job_->outcome.status==in::Status::saved && job_->outcome.file) final=*job_->outcome.file;
        if (workflow_.closed(job_->intent,raw_input::Drain::closedAndDrained,final,job_->path)) {
            job_.reset(); clearGrant(); bump();
        }
    }
private:
    struct RefreshTask final : RefreshWork {
        RefreshTask(sel::Refresh exact,std::shared_ptr<RefreshReader> source)
            :ticket(std::move(exact)),reader(std::move(source)) {}
        void read() noexcept override {
            try {if(ticket.active()) result=reader->read(ticket);}
            catch (...) {}
        }
        void retired() noexcept override {done.store(true,std::memory_order_release);}
        const sel::Refresh ticket;
        const std::shared_ptr<RefreshReader> reader;
        sel::Read result;
        std::atomic_bool done{};
    };

    [[nodiscard]] bool canRefresh() const noexcept {
        return visible_ && version_ && version_!=std::numeric_limits<Id>::max() &&
               !job_ && !reviewWorker_ && !refreshTask_ &&
               broker_->phase()==ho::Phase::idle;
    }
    [[nodiscard]] std::optional<sel::Refresh> beginRefresh() {
        invalidate();
        preferred_.clear(); issue_=Issue::none;
        auto ticket=selector_.begin(true);
        if (!ticket) issue_=Issue::inputListUnavailable;
        return ticket;
    }
    void acceptRefresh(const sel::Refresh& ticket,sel::Read result) {
        if (!selector_.accept(ticket,std::move(result)) || selector_.status()!=sel::Status::listed) {
            selector_.invalidate();
            issue_=Issue::inputListUnavailable;
            return;
        }
        std::vector<InputRow> next;
        for (const auto& row:selector_.items()) {
            const auto target=selector_.choose(row.refreshed,row.slot);
            if (!target) continue;
            if (reviewedMode()) {
                next.push_back({row.refreshed,row.slot,label(row.display),0,0});
                continue; // exact identity; no format probe before consent
            }
            const auto fmt=sdk_->shape(*target);
            if (!usable(fmt)) {issue_=Issue::exactFormatUnavailable; continue;}
            next.push_back({row.refreshed,row.slot,label(row.display),fmt.channels,fmt.rate});
        }
        preferred_=std::move(next);
    }
    void abandonRefresh() noexcept {
        if (refreshState()!=RefreshState::reading) return;
        // Revoking the ticket is also the worker's cancellation signal.
        // No OS callback runs synchronously on the presentation owner.
        selector_.invalidate();
        bump();
    }
    void settleRefresh() {
        if (!refreshTask_ || !refreshTask_->done.load(std::memory_order_acquire)) return;
        auto work=std::move(refreshTask_);
        if (visible_ && version_ && work->ticket.active()) {
            try {acceptRefresh(work->ticket,std::move(work->result));}
            catch (...) {
                selector_.invalidate();
                preferred_.clear();
                issue_=Issue::inputListUnavailable;
            }
        }
        bump();
    }
    struct ReviewedCommand {ho::ReviewAction press; Id ticket; unsigned channel; ho::ReviewFormat format;};
    struct Job {
        Job(std::shared_ptr<Backend> s,std::shared_ptr<ho::Broker> b,ho::Offer o,raw_input::Choice choice,
            fs::path p,Lease x,Id permission,std::optional<ReviewedCommand> command)
            : sdk(std::move(s)),broker(std::move(b)),offer(std::move(o)),chosen(choice),path(std::move(p)),
              exclusive(std::move(x)),policy(permission),reviewed(std::move(command)) {}
        std::shared_ptr<Backend> sdk;
        std::shared_ptr<ho::Broker> broker;
        const ho::Offer offer;
        const raw_input::Choice chosen;
        const fs::path path;
        const Lease exclusive;
        const Id policy;
        const std::optional<ReviewedCommand> reviewed;
        Id intent{};
        in::Control control;
        in::Outcome outcome;
        std::atomic_bool started{},closed{};
        bool permit() const noexcept {
            if (control.revoked() || !exclusive->current()) return false;
            const auto current=broker->permission(offer);
            return current.policyRevision==policy && ho::verifies(offer,current);
        }
        struct BoundPort final : in::Port {
            BoundPort(Job& j,Port& p,std::shared_ptr<const std::atomic<ho::Access>> a,Backend::Worker& w)
                :job(j),original(p),relay(std::move(a)),worker(w) {}
            Job& job;
            Port& original;
            std::shared_ptr<const std::atomic<ho::Access>> relay;
            Backend::Worker& worker;
            raw_input::Drain drain{};
            bool knownMix() noexcept {
                if(!job.reviewed) return true;
                const auto shape=worker.preparedMix(original);
                return shape && *shape==job.reviewed->format;
            }
            in::AuthorizedIdentity identity() const noexcept override {return original.identity();}
            wasapi_raw::Access permission() const noexcept override {
                return relay && relay->load()==ho::Access::allowed && job.permit()?
                    original.permission():wasapi_raw::Access::denied;
            }
            wasapi_raw::NativeFormat inspect() noexcept override {
                const auto format=original.inspect();
                return knownMix()?format:wasapi_raw::NativeFormat{};
            }
            in::Traffic prepare() noexcept override {
                return knownMix() && permission()==ho::Access::allowed?original.prepare():in::Traffic::faulty;
            }
            in::Traffic start() noexcept override {
                const auto status=original.start();
                if(status==in::Traffic::ready) job.started.store(true);
                return status;
            }
            in::Traffic wait() noexcept override {return original.wait();}
            in::Traffic packet(wasapi_raw::PacketView& p) noexcept override {return original.packet(p);}
            bool release() noexcept override {return original.release();}
            raw_input::Drain closeAndDrain() noexcept override {
                if (drain!=raw_input::Drain::closedAndDrained) drain=original.closeAndDrain();
                return drain;
            }
        };
        void run() noexcept { runOn(sdk->ownerThread()); }
        void runOn(std::unique_ptr<Backend::Worker> owner) noexcept {
            auto delivery=owner && permit()?(reviewed?
                owner->takeReviewed(broker,offer.nonce,reviewed->press,reviewed->ticket,reviewed->channel):
                owner->take(broker,offer.nonce)):std::nullopt;
            if (!delivery || !delivery->port) {
                broker->cancel(offer.nonce);
                // Real native take contract never returns an empty client with
                // a live issued lease. Uncertain state retains exactly this
                // authority; absence or a timeout is not the drain proof.
                while (broker->phase()!=ho::Phase::idle) std::this_thread::sleep_for(std::chrono::milliseconds(100));
                closed.store(true); return;
            }
            BoundPort port(*this,*delivery->port,delivery->lease.currentAccess,*owner);
            raw_input::Take raw;
            std::unique_ptr<in::Transport> transport;
            try {
                if (delivery->lease.sameOffer.nonce==offer.nonce && delivery->lease.sameOffer.input==chosen &&
                    delivery->lease.sameOffer.target.pathForActivation()==offer.target.pathForActivation() &&
                    delivery->lease.currentAccess && permit() &&
                    (!reviewed || owner->bindReviewedMix(*delivery->port,reviewed->format,delivery->lease,control))) {
                    transport=std::make_unique<in::Transport>(true);
                    outcome=transport->run({offer.target,chosen,path,offer.nonce,true},control,port,raw);
                }
            } catch (...) {control.revoke();}
            // Transport can bail out before it tries close. Handle both that
            // and its full handoff. Never destroy a quarantined COM port off
            // its apartment, and never retry open.
            while (port.closeAndDrain()!=raw_input::Drain::closedAndDrained) {
                control.revoke();
                outcome.file.reset();
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            if (outcome.retainedLease) {
                raw.revoke(outcome.retainedLease);
                (void)raw.close(outcome.retainedLease,raw_input::Drain::closedAndDrained);
            }
            delivery.reset(); // release sole native client before broker reply
            while (!broker->closedIssued(offer.nonce,raw_input::Drain::closedAndDrained))
                std::this_thread::sleep_for(std::chrono::milliseconds(100)); // ownership inconsistency stays held
            owner.reset();
            closed.store(true);
        }
    };

    struct ReviewWorker {
        ReviewWorker(std::shared_ptr<Backend> d,std::shared_ptr<ho::Broker> b,ho::Offer a,ho::ReviewAction press)
            :sdk(std::move(d)),broker(std::move(b)),authorization(std::move(a)),action(press) {}
        std::shared_ptr<Backend> sdk;
        std::shared_ptr<ho::Broker> broker;
        const ho::Offer authorization;
        const ho::ReviewAction action;
        std::atomic_bool done{};
        std::mutex mutex;
        std::condition_variable wake;
        std::optional<ho::FormatReview> review;
        std::shared_ptr<Job> start;
        bool cancelled{};
        std::optional<ho::FormatReview> result() {
            std::scoped_lock lock(mutex); return cancelled?std::nullopt:review;
        }
        bool dispatch(const std::shared_ptr<Job>& job) {
            std::scoped_lock lock(mutex);
            if(cancelled || !review || start || done.load()) return false;
            start=job; wake.notify_one(); return true;
        }
        void cancel() {
            std::scoped_lock lock(mutex);
            cancelled=true; wake.notify_one();
        }
        void run() noexcept {
            auto owner=sdk->ownerThread();
            const auto r=owner?owner->review(broker,authorization.nonce,action):std::nullopt;
            std::shared_ptr<Job> job;
            {
                std::unique_lock lock(mutex);
                if(!cancelled && r && r->gesture==action.gesture && r->view==action.view && r->format.valid()) {
                    review=r;
                    wake.wait(lock,[&] {return cancelled || bool(start);});
                    job=std::move(start);
                }
            }
            if(job) job->runOn(std::move(owner)); // exactly the original MTA; never remarshal to UI
            else broker->cancel(authorization.nonce);
            owner.reset();
            done.store(true);
        }
    };

    [[nodiscard]] bool reviewedMode() const noexcept {return mode_==Mode::retainedReviewCandidate;}
    Id nextGesture() noexcept {return gesture_==std::numeric_limits<Id>::max()?0:++gesture_;}
    static bool usable(const wasapi_raw::NativeFormat& f) noexcept {
        return f.sharedFloat32 && (f.rate==44100 || f.rate==48000) && f.channels &&
            f.channels<=32 && f.bytesPerFrame==sizeof(float)*f.channels;
    }
    static bool exactLocalParent(const fs::path& p) noexcept try {
        if (p.root_name().native().starts_with(fs::path::string_type(1,fs::path::value_type(92)))) return false;
        std::error_code e;
        return p.is_absolute() && p==p.lexically_normal() && fs::canonical(p,e)==p && !e &&
               fs::is_directory(p,e) && !e;
    } catch (...) {return false;}
    bool matchesSelection() const noexcept {
        if (!selected_ || !selected_->active() || !choice_.input) return false;
        if(reviewedMode()) return true;
        const auto fmt=sdk_->shape(*selected_);
        return usable(fmt) && fmt.rate==choice_.rate && fmt.channels==choice_.channels;
    }
    bool current(Id v) const noexcept {return visible_ && v && v==version_;}
    void bump() noexcept {if(version_) version_=version_==std::numeric_limits<Id>::max()?0:version_+1;}
    void observe(ui::Access state) {
        if (permissionSequence_==std::numeric_limits<Id>::max()) {revoke(); return;}
        const auto before=workflow_.view().version;
        if (workflow_.observePermission({++permissionSequence_,state})) revoke();
        if (workflow_.view().version!=before) bump();
    }
    void revoke() noexcept {
        if (job_) job_->control.revoke();
        if (reviewWorker_) reviewWorker_->cancel();
        if (attempt_) broker_->cancel(attempt_);
    }
    void invalidate() {
        if (workflow_.forgetInput(choice_)) revoke();
        selected_.reset(); choice_={};
        revoke(); clearGrantIfIdle(); bump();
    }
    void clearGrantIfIdle() {
        if (!job_ && broker_->phase()==ho::Phase::idle && attempt_) clearGrant();
    }
    void clearGrant() {
        offer_.reset(); attempt_=allowed_=0;
        review_.reset(); chosenChannel_.reset();
        observe(ui::Access::unknown);
    }
    bool fresh(const ho::Offer& offer) const noexcept {
        const auto e=broker_->permission(offer);
        return allowed_ && e.policyRevision==allowed_ && ho::verifies(offer,e);
    }
    static std::string label(std::wstring_view w) {
        std::string s;
        for (std::size_t i=0;i<w.size();++i) {
            auto c=static_cast<std::uint32_t>(w[i]);
            if (c>=0xd800 && c<=0xdbff && i+1<w.size()) {
                const auto l=static_cast<std::uint32_t>(w[i+1]);
                if (l>=0xdc00 && l<=0xdfff) {c=0x10000+(c-0xd800)*1024+(l-0xdc00); ++i;}
            }
            if ((c>=0xd800 && c<=0xdfff) || c>0x10ffff) c=0xfffd;
            if (c<0x80) s+=static_cast<char>(c);
            else {
                const unsigned count=c<0x800?1:c<0x10000?2:3;
                s+=static_cast<char>((count==1?0xc0:count==2?0xe0:0xf0)|(c>>(6*count)));
                for (unsigned j=count;j>0;--j) s+=static_cast<char>(0x80|((c>>(6*(j-1)))&63));
            }
        }
        return s;
    }
    std::shared_ptr<Backend> sdk_;
    const RefreshPorts refreshPorts_;
    std::shared_ptr<ho::Broker> broker_;
    ui::Workflow workflow_;
    sel::Session selector_;
    std::optional<mic_activation::Target> selected_;
    std::vector<InputRow> preferred_;
    Issue issue_{};
    raw_input::Choice choice_;
    std::optional<ho::Offer> offer_;
    std::shared_ptr<Job> job_;
    std::shared_ptr<RefreshTask> refreshTask_;
    const Mode mode_;
    std::shared_ptr<ReviewWorker> reviewWorker_;
    std::optional<ho::FormatReview> review_;
    std::optional<unsigned> chosenChannel_;
    Id gesture_{};
    Id version_{1},incarnation_{},permissionSequence_{},attempt_{},allowed_{};
    ho::Phase lastPhase_{};
    bool visible_{};
};

}
