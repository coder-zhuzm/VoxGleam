#pragma once
#include "core/recording/raw_capture_workflow.hpp"
#include "core/recording/windows_capture_selector.hpp"
#include "core/recording/windows_input_handoff.hpp"
#include <chrono>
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

struct InputRow { Id catalog{},object{}; std::string name; unsigned channels{},rate{}; };
enum class Issue { none, inputListUnavailable, exactFormatUnavailable, inputChanged };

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
           std::shared_ptr<ho::PermissionSource> trusted,bool enable=false)
        : sdk_(std::move(sdk)),broker_(std::make_shared<ho::Broker>(cookies,trusted,enable)),
          workflow_(ui::Platform::windows,enable && sdk_ && cookies && trusted) {}
    Bridge(const Bridge&)=delete;
    Bridge& operator=(const Bridge&)=delete;
    ~Bridge() { try { leave(); } catch (...) {} }

    [[nodiscard]] bool mayLeave() const noexcept {
        return !job_ && broker_->phase()==ho::Phase::idle;
    }
    void appear() {
        if (!mayLeave() || visible_) return;
        workflow_.appear(); visible_=workflow_.view().next!=ui::Need::hidden;
        bump();
    }
    void leave() {
        visible_=false;
        (void)workflow_.disappear();
        selector_.invalidate();
        invalidate();
        tick();
    }
    [[nodiscard]] Issue lastIssue() const noexcept { return issue_; }
    [[nodiscard]] ui::View view() const {
        auto v=workflow_.view();
        if (!visible_) return v;
        v.version=version_;
        const auto phase=broker_->phase();
        if (phase!=ho::Phase::idle && phase!=ho::Phase::ready && !job_) {
            v.permission=ui::PermissionAction::waiting;
            v.mayChooseInput=v.mayChooseFolder=v.mayStart=false;
        } else if (phase==ho::Phase::idle && selected_ && selected_->active() && !job_) {
            // Deliberate action on this selected interface only. This is
            // not Windows Settings or a generic privacy status check.
            v.permission=ui::PermissionAction::askSystem;
        }
        if (phase!=ho::Phase::ready || !allowed_) v.mayStart=false;
        return v;
    }

    [[nodiscard]] std::vector<InputRow> refresh(bool pressed) {
        if (!pressed || !visible_ || job_ || broker_->phase()!=ho::Phase::idle) return {};
        invalidate();
        preferred_.clear(); issue_=Issue::none;
        const auto ticket=selector_.begin(true);
        if (!ticket || !selector_.accept(*ticket,sdk_->read(*ticket)) || selector_.status()!=sel::Status::listed) {
            issue_=Issue::inputListUnavailable;
            return {};
        }
        std::vector<InputRow> out;
        for (const auto& row:selector_.items()) {
            const auto target=selector_.choose(row.refreshed,row.slot);
            if (!target) continue;
            const auto fmt=sdk_->shape(*target);
            if (!usable(fmt)) {issue_=Issue::exactFormatUnavailable; continue;}
            out.push_back({row.refreshed,row.slot,label(row.display),fmt.channels,fmt.rate});
            preferred_.push_back({row.refreshed,row.slot,{},fmt.channels,fmt.rate});
        }
        return out;
    }
    bool choose(Id seen,Id registry,Id slot,unsigned channel) {
        if (!current(seen) || job_ || broker_->phase()!=ho::Phase::idle ||
            incarnation_==std::numeric_limits<Id>::max()) return false;
        auto target=selector_.choose(registry,slot);
        if (!target) return false;
        const auto fmt=sdk_->shape(*target);
        if (!usable(fmt) || channel>=fmt.channels) {issue_=Issue::exactFormatUnavailable; return false;}
        if (std::none_of(preferred_.begin(),preferred_.end(),[&](const auto& r) {
                return r.catalog==registry && r.object==slot && r.channels==fmt.channels && r.rate==fmt.rate;
            })) {issue_=Issue::inputChanged; return false;}
        issue_=Issue::none;
        const raw_input::Choice next{slot,++incarnation_,registry,fmt.rate,fmt.channels,channel};
        if (!workflow_.chooseInput(workflow_.view().version,{next,true,false,true})) return false;
        selected_=std::move(target); choice_=next; bump();
        return true;
    }
    bool askPermission(Id seen,bool pressed) {
        if (!current(seen) || !pressed || job_ || attempt_ || !matchesSelection()) return false;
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
        auto next=std::make_shared<Job>(sdk_,broker_,*offer_,path,std::move(exclusive),allowed_);
        const auto request=workflow_.record(workflow_.view().version,true,{choice_,true,true,true},
                                            {permissionSequence_,ui::Access::granted});
        if (!request) return false;
        next->intent=request->intent;
        job_=next; bump();
        try {
            std::thread([next] {next->run();}).detach();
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
        if (!current(seen) || !pressed || !job_) return false;
        (void)workflow_.cancel(workflow_.view().version,true);
        revoke(); bump(); return true;
    }

    // Owner receives an authoritative endpoint-change event with the exact
    // displayed revision (or a session-wide loss). No re-enumerate/reopen.
    void remove(Id registry,Id object) {
        if (!choice_.input || (registry && registry!=choice_.catalog) || (object && object!=choice_.input)) return;
        selector_.invalidate();
        preferred_.clear(); issue_=Issue::inputChanged;
        invalidate();
    }

    void tick() {
        if (!visible_ && !job_ && !attempt_) return;
        const auto phase=broker_->phase();
        if (phase!=lastPhase_) {lastPhase_=phase; bump();}
        if (attempt_ && offer_) {
            if (phase==ho::Phase::idle && !job_) clearGrant();
            else if (!offer_->target.active()) invalidate();
            else if (phase==ho::Phase::ready) {
                const auto e=broker_->permission(*offer_);
                broker_->observe(attempt_,e);
                if (ho::verifies(*offer_,e) && broker_->phase()==ho::Phase::ready) {
                    if (!allowed_) {allowed_=e.policyRevision; observe(ui::Access::granted);}
                } else observe(e.access==ho::Access::denied?ui::Access::denied:ui::Access::unknown);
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
    struct Job {
        Job(std::shared_ptr<Backend> s,std::shared_ptr<ho::Broker> b,ho::Offer o,fs::path p,Lease x,Id permission)
            : sdk(std::move(s)),broker(std::move(b)),offer(std::move(o)),path(std::move(p)),
              exclusive(std::move(x)),policy(permission) {}
        std::shared_ptr<Backend> sdk;
        std::shared_ptr<ho::Broker> broker;
        const ho::Offer offer;
        const fs::path path;
        const Lease exclusive;
        const Id policy;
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
            BoundPort(Job& j,Port& p,std::shared_ptr<const std::atomic<ho::Access>> a)
                :job(j),original(p),relay(std::move(a)) {}
            Job& job;
            Port& original;
            std::shared_ptr<const std::atomic<ho::Access>> relay;
            raw_input::Drain drain{};
            in::AuthorizedIdentity identity() const noexcept override {return original.identity();}
            wasapi_raw::Access permission() const noexcept override {
                return relay && relay->load()==ho::Access::allowed && job.permit()?
                    original.permission():wasapi_raw::Access::denied;
            }
            wasapi_raw::NativeFormat inspect() noexcept override {return original.inspect();}
            in::Traffic prepare() noexcept override {return original.prepare();}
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
        void run() noexcept {
            auto owner=sdk->ownerThread();
            auto delivery=owner && permit()?owner->take(broker,offer.nonce):std::nullopt;
            if (!delivery || !delivery->port) {
                broker->cancel(offer.nonce);
                // Real native take contract never returns an empty client with
                // a live issued lease. Uncertain state retains exactly this
                // authority; absence or a timeout is not the drain proof.
                while (broker->phase()!=ho::Phase::idle) std::this_thread::sleep_for(std::chrono::milliseconds(100));
                closed.store(true); return;
            }
            BoundPort port(*this,*delivery->port,delivery->lease.currentAccess);
            raw_input::Take raw;
            std::unique_ptr<in::Transport> transport;
            try {
                if (delivery->lease.sameOffer.nonce==offer.nonce && delivery->lease.sameOffer.input==offer.input &&
                    delivery->lease.sameOffer.target.pathForActivation()==offer.target.pathForActivation() &&
                    delivery->lease.currentAccess && permit()) {
                    transport=std::make_unique<in::Transport>(true);
                    outcome=transport->run({offer.target,offer.input,path,offer.nonce,true},control,port,raw);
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
        if (!selected_ || !selected_->active()) return false;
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
    std::shared_ptr<ho::Broker> broker_;
    ui::Workflow workflow_;
    sel::Session selector_;
    std::optional<mic_activation::Target> selected_;
    std::vector<InputRow> preferred_;
    Issue issue_{};
    raw_input::Choice choice_;
    std::optional<ho::Offer> offer_;
    std::shared_ptr<Job> job_;
    Id version_{1},incarnation_{},permissionSequence_{},attempt_{},allowed_{};
    ho::Phase lastPhase_{};
    bool visible_{};
};

}
