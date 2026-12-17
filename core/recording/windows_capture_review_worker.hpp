#pragma once
#include "core/recording/windows_capture_bridge.hpp"

namespace voxgleam::recording::windows_capture::review_worker {

// Created by the application's real permission/activation authority, not
// a list of devices, UI checkbox, privacy status, HRESULT or output port.
// Keep the same approval object for this exact broker/offer/policy epoch.
// Withdrawal returns no approval; a new object never refreshes an old loan.
struct Approval {
    std::weak_ptr<ho::Broker> issuer;
    ho::Offer exact;
    std::shared_ptr<ho::PermissionSource> independentPolicy;
    Id policyRevision{};
};
class Authority {
public:
    virtual ~Authority()=default;
    // Trusted passive owner snapshot only; never prompts or activates.
    [[nodiscard]] virtual std::shared_ptr<const Approval> current(const ho::Broker&,Id) const noexcept=0;
};
class Apartment {
public:
    virtual ~Apartment()=default;
    [[nodiscard]] virtual bool currentOwnerMta() const noexcept=0;
};

struct Descriptor {
    ho::ReviewFormat format;
    unsigned bits{},bytesPerFrame{};
    Id authorization{},catalog{},incarnation{};
    friend bool operator==(const Descriptor&,const Descriptor&)=default;
};
struct Issued {
    std::shared_ptr<ho::Broker> issuer;
    ho::Lease proof;
    std::unique_ptr<in::Port> port;
};
// Actual SDK implementation wraps the retained GIT loan and adopted Port;
// a fake can only enter through this isolated dependency. No pointer cast,
// new native activation, Settings, permission or COM marshalling here.
class Operations {
public:
    virtual ~Operations()=default;
    virtual std::optional<ho::FormatReview> review(const std::shared_ptr<ho::Broker>&,
                                                   Id,ho::ReviewAction) noexcept=0;
    virtual std::optional<Issued> take(const std::shared_ptr<ho::Broker>&,Id,ho::ReviewAction,
                                        Id,unsigned) noexcept=0;
    virtual bool bind(in::Port&,const Descriptor&,const in::Control&) noexcept=0;
    virtual std::optional<Descriptor> inspected(const in::Port&) noexcept=0;
};

inline bool boundApproval(const Approval& a,const std::shared_ptr<ho::Broker>& broker,Id nonce) noexcept {
    return broker && a.issuer.lock()==broker && nonce && a.exact.nonce==nonce &&
        a.exact.input.input && a.exact.input.catalog && a.exact.input.incarnation &&
        a.exact.target.active() && a.independentPolicy && a.policyRevision;
}
inline bool fresh(const Approval& a,const std::shared_ptr<ho::Broker>& broker,Id nonce) noexcept {
    if (!boundApproval(a,broker,nonce)) return false;
    // Both the external trusted lease and the issuer agree. Neither a
    // successful SDK call nor a status logger can create either evidence.
    // For retained Review/Record additionally validate the actual slot via
    // retainedFresh(); issued streams no longer hold a retained cookie.
    const auto independent=a.independentPolicy->read(a.exact);
    const auto issued=broker->permission(a.exact);
    return independent.policyRevision==a.policyRevision && issued.policyRevision==a.policyRevision &&
        ho::verifies(a.exact,independent) && ho::verifies(a.exact,issued);
}

class Worker final : public Backend::Worker {
public:
    Worker(std::unique_ptr<Apartment> owner,std::unique_ptr<Operations> ops,
           std::shared_ptr<const Authority> a) noexcept
        :apartment_(std::move(owner)),ops_(std::move(ops)),authority_(std::move(a)) {}
    std::optional<Backend::Delivered> take(const std::shared_ptr<ho::Broker>&,Id) noexcept override {
        return {}; // reviewed route has no legacy fallback
    }
    std::optional<ho::FormatReview> review(const std::shared_ptr<ho::Broker>& broker,
                                           Id nonce,ho::ReviewAction action) noexcept override {
        if (!local() || approval_ || !real(action) || !broker || broker->phase()!=ho::Phase::ready) return {};
        const auto grant=authority_->current(*broker,nonce);
        if (!retainedFresh(grant,broker,nonce)) return {};
        const auto reviewed=ops_->review(broker,nonce,action);
        if (!reviewed || reviewed->gesture!=action.gesture || reviewed->view!=action.view ||
            !reviewed->format.valid() || (grant->exact.input.rate && reviewed->format.rate!=grant->exact.input.rate) ||
            (grant->exact.input.channels && reviewed->format.channels!=grant->exact.input.channels) ||
            broker->phase()!=ho::Phase::reviewed || !isCurrent(grant,broker,nonce) ||
            !retainedFresh(grant,broker,nonce,true)) {
            broker->cancel(nonce);
            return {};
        }
        approval_=grant;
        review_=*reviewed;
        issuer_=broker;
        return reviewed;
    }
    std::optional<Backend::Delivered> takeReviewed(const std::shared_ptr<ho::Broker>& broker,
                   Id nonce,ho::ReviewAction action,Id ticket,unsigned channel) noexcept override {
        if (!local() || used_ || !review_ || issuer_!=broker || !approval_ ||
            nonce!=approval_->exact.nonce || !real(action) || action.gesture<=review_->gesture ||
            action.view!=review_->view || ticket!=review_->gesture || channel>=review_->format.channels ||
            broker->phase()!=ho::Phase::reviewed) return {};
        used_=true; // never reissue after an attempted ownership transfer
        if (!isCurrent(approval_,broker,nonce) || !retainedFresh(approval_,broker,nonce,true)) {
            broker->cancel(nonce);
            return {};
        }
        auto value=ops_->take(broker,nonce,action,ticket,channel);
        if (!value) {broker->cancel(nonce); return {};}
        const auto& wanted=approval_->exact;
        const auto& got=value->proof.sameOffer;
        const auto& c=got.input;
        const auto match=value->issuer==broker && got.nonce==nonce &&
            got.retainedIdentity.same(wanted.retainedIdentity) && c.input==wanted.input.input &&
            c.catalog==wanted.input.catalog && c.incarnation==wanted.input.incarnation &&
            got.target.pathForActivation()==wanted.target.pathForActivation() &&
            c.rate==review_->format.rate && c.channels==review_->format.channels && c.monoChannel==channel &&
            value->port && value->proof.currentAccess && value->proof.currentAccess->load()==ho::Access::allowed &&
            broker->phase()==ho::Phase::issued && isCurrent(approval_,broker,nonce) &&
            in::detail::exact({wanted.target,c,{},nonce,true},value->port->identity());
        if (!match) {
            // Even an invalid result may own the apartment-local port. Do
            // not drop it or manufacture a close acknowledgement.
            retire(std::move(*value),broker,nonce);
            return {};
        }
        exactChoice_=c;
        expected_={review_->format,32,4u*c.channels,nonce,c.catalog,c.incarnation};
        candidate_=value->port.get();
        relay_=value->proof.currentAccess;
        return Backend::Delivered{std::move(value->proof),std::move(value->port)};
    }
    bool bindReviewedMix(in::Port& port,const ho::ReviewFormat& format,const ho::Lease& proof,
                         const in::Control& ctl) noexcept override {
        if (!routeCurrent(port) || bindTried_ || !used_ || format!=expected_.format ||
            proof.currentAccess!=relay_ || proof.sameOffer.nonce!=expected_.authorization ||
            !proof.sameOffer.retainedIdentity.same(approval_->exact.retainedIdentity) ||
            proof.sameOffer.input!=exactChoice_ ||
            proof.sameOffer.target.pathForActivation()!=approval_->exact.target.pathForActivation() ||
            ctl.revoked() || ctl.stopping()) return false;
        bindTried_=true;
        bound_=ops_->bind(port,expected_,ctl);
        return bound_;
    }
    std::optional<ho::ReviewFormat> preparedMix(in::Port& port) noexcept override {
        if(!bound_ || !routeCurrent(port)) return {};
        const auto got=ops_->inspected(port); // metadata, never GetMixFormat
        return got && *got==expected_ && routeCurrent(port)?std::optional{got->format}:std::nullopt;
    }

private:
    static bool real(ho::ReviewAction p) noexcept {return p.explicitPress && p.view && p.gesture;}
    bool local() const noexcept {
        return owner_==std::this_thread::get_id() &&
            apartment_ && ops_ && authority_ && apartment_->currentOwnerMta();
    }
    bool retainedFresh(const std::shared_ptr<const Approval>& grant,const std::shared_ptr<ho::Broker>& broker,
                       Id nonce,bool requireBound=false) noexcept {
        if (!grant || !boundApproval(*grant,broker,nonce) || authority_->current(*broker,nonce)!=grant) return false;
        const auto& a=*grant;
        const auto independent=a.independentPolicy->read(a.exact);
        if (independent.policyRevision!=a.policyRevision) return false;
        const auto observed=broker->retainedAttempt(a.exact,independent);
        if (!observed || (requireBound && !observed->ownerBound()) ||
            observed->attempt()!=nonce || observed->policyRevision()!=a.policyRevision ||
            observed->catalog()!=a.exact.input.catalog || observed->incarnation()!=a.exact.input.incarnation)
            return false;
        const auto latest=a.independentPolicy->read(a.exact);
        return latest.policyRevision==a.policyRevision && ho::verifies(a.exact,latest) &&
            authority_->current(*broker,nonce)==grant && observed->live();
    }
    bool isCurrent(const std::shared_ptr<const Approval>& grant,const std::shared_ptr<ho::Broker>& broker,
                   Id nonce) const noexcept {
        return grant && broker && authority_->current(*broker,nonce)==grant && fresh(*grant,broker,nonce);
    }
    bool routeCurrent(const in::Port& port) const noexcept {
        return local() && &port==candidate_ && relay_ && relay_->load()==ho::Access::allowed &&
            isCurrent(approval_,issuer_,expected_.authorization) && approval_->exact.target.active();
    }
    static void retire(Issued found,const std::shared_ptr<ho::Broker>& request,Id expected) noexcept {
        // Same owner thread even on mismatch. The actual borrowed client
        // may belong to an issuer that cannot be handed to this Bridge.
        auto broker=found.issuer;
        const auto nonce=broker==request?expected:found.proof.sameOffer.nonce;
        if (broker && nonce) broker->cancel(nonce);
        if (found.port) {
            while (found.port->closeAndDrain()!=raw_input::Drain::closedAndDrained)
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            found.port.reset();
            if (broker && nonce) (void)broker->closedIssued(nonce,raw_input::Drain::closedAndDrained);
        }
        // No port means no independent retirement evidence. Any issued
        // broker state remains held; the Bridge must not reuse that owner.
    }
    const std::thread::id owner_=std::this_thread::get_id();
    std::unique_ptr<Apartment> apartment_; // release apartment last
    std::unique_ptr<Operations> ops_;
    std::shared_ptr<const Authority> authority_;
    std::shared_ptr<const Approval> approval_;
    std::shared_ptr<ho::Broker> issuer_;
    std::optional<ho::FormatReview> review_;
    Descriptor expected_;
    raw_input::Choice exactChoice_;
    const in::Port* candidate_{};
    std::shared_ptr<std::atomic<ho::Access>> relay_;
    bool used_{},bindTried_{},bound_{};
};

#if defined(_WIN32) && defined(VOXGLEAM_ENABLE_WINDOWS_REVIEWED_CAPTURE_WORKER) && VOXGLEAM_ENABLE_WINDOWS_REVIEWED_CAPTURE_WORKER
// The Bridge calls this once on its dedicated thread. No trusted authority
// and no explicit optional candidate configuration means no MTA or worker.
[[nodiscard]] std::unique_ptr<Backend::Worker> enterWindowsMta(
    std::shared_ptr<const Authority> authority,bool enableCandidate=false) noexcept;
#endif

}
