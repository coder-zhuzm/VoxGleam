// Real retained-client broker, simulated native operations and apartment.
// No calls to any platform permission or device.
#include "core/recording/windows_capture_review_worker.hpp"
#include <cstdio>
#include <functional>
#include <stdexcept>

namespace rw=voxgleam::recording::windows_capture::review_worker;
namespace w=voxgleam::recording::windows_capture;
namespace h=w::ho;
namespace t=w::in;
void check(bool ok,const char* why){if(!ok) throw std::runtime_error(why);}
struct Policy final : h::PermissionSource {
    h::Access value{h::Access::allowed};
    h::Id revision=9;
    std::function<void()> duringRead;
    h::Evidence read(const h::Offer& o) noexcept override {
        if (const auto hook=std::exchange(duringRead,{})) hook();
        return {o.nonce,o.input.catalog,o.input.incarnation,revision,value};
    }
};
struct Authority final : rw::Authority {
    std::shared_ptr<const rw::Approval> grant;
    std::shared_ptr<const rw::Approval> current(const h::Broker&,h::Id) const noexcept override {return grant;}
};
struct Cookies final : h::CookieOwner {
    bool revoke(h::Cookie cookie) noexcept override {return cookie==38;}
};
struct Context final : rw::Apartment {
    const std::thread::id owner=std::this_thread::get_id();
    bool currentOwnerMta() const noexcept override {return owner==std::this_thread::get_id();}
};
struct Log {
    unsigned reviews{},takes{},binds{},starts{};
    bool wrongOffer{},alteredCached{},revokeAfterReview{},closed{};
    std::shared_ptr<Policy> independent;
};
constexpr h::ReviewFormat stereo{48000,2,3};
struct Port final : t::Port {
    h::Lease lease;
    Log& log;
    bool checked{};
    Port(h::Lease l,Log& trace):lease(std::move(l)),log(trace){}
    t::AuthorizedIdentity identity() const noexcept override {
        const auto& offer=lease.sameOffer;
        return {offer.target.pathForActivation(),offer.nonce,offer.input.catalog,offer.input.incarnation,true,true};
    }
    h::Access permission() const noexcept override {return lease.currentAccess->load();}
    t::wf::NativeFormat inspect() noexcept override {checked=true; return {48000,2,8,true};}
    t::Traffic prepare() noexcept override {return t::Traffic::ready;}
    t::Traffic start() noexcept override {++log.starts; return t::Traffic::faulty;}
    t::Traffic wait() noexcept override {return t::Traffic::idle;}
    t::Traffic packet(t::wf::PacketView&) noexcept override {return t::Traffic::idle;}
    bool release() noexcept override {return false;}
    t::raw::Drain closeAndDrain() noexcept override {log.closed=true; return t::raw::Drain::closedAndDrained;}
};
struct Operations final : rw::Operations {
    Log& log;
    explicit Operations(Log& trace):log(trace){}
    std::optional<h::FormatReview> review(const std::shared_ptr<h::Broker>& broker,
                                         h::Id nonce,h::ReviewAction p) noexcept override try {
        ++log.reviews;
        const auto work=broker->claimReview(nonce,p);
        if(!work) return {};
        if(log.revokeAfterReview) log.independent->value=h::Access::denied;
        return broker->completeReview(*work,stereo);
    } catch(...) {return {};}
    std::optional<rw::Issued> take(const std::shared_ptr<h::Broker>& broker,h::Id nonce,h::ReviewAction press,
                                    h::Id ticket,unsigned channel) noexcept override try {
        ++log.takes;
        const auto taken=broker->claimReviewedStart(nonce,press,ticket,channel);
        if(!taken) return {};
        auto grant=broker->completeStart(taken->exact,true,true);
        if(!grant) return {};
        auto port=std::make_unique<Port>(*grant,log);
        if(log.wrongOffer) ++grant->sameOffer.input.incarnation;
        return rw::Issued{broker,std::move(*grant),std::move(port)};
    } catch(...) {return {};}
    bool bind(t::Port& port,const rw::Descriptor& a,const t::Control&) noexcept override {
        ++log.binds;
        const auto capture=port.identity();
        return a.format==stereo && a.bits==32 && a.bytesPerFrame==8 &&
            a.authorization==capture.authorization && a.catalog==capture.catalog &&
            a.incarnation==capture.incarnation;
    }
    std::optional<rw::Descriptor> inspected(const t::Port& p) noexcept override {
        const auto* own=dynamic_cast<const Port*>(&p); // test seam only
        if(!own || !own->checked) return {};
        const auto i=p.identity();
        const auto f=log.alteredCached?h::ReviewFormat{48000,2,9}:stereo;
        return rw::Descriptor{f,32,8,i.authorization,i.catalog,i.incarnation};
    }
};
struct Scenario {
    const t::act::InterfaceRow row{L"capture-fake-path",t::act::Source::exactActiveCaptureInterface};
    t::act::InterfaceDirectory selected{std::span(&row,1)};
    std::shared_ptr<Policy> owned=std::make_shared<Policy>(), external=std::make_shared<Policy>();
    std::shared_ptr<Cookies> cookies=std::make_shared<Cookies>();
    std::shared_ptr<h::Broker> broker=std::make_shared<h::Broker>(cookies,owned,true,h::ReviewMode::required);
    std::shared_ptr<Authority> authority=std::make_shared<Authority>();
    Log trace;
    h::Id nonce{};
    explicit Scenario(bool issueScope=true) {
        trace.independent=external;
        const auto target=selected.choose(1);
        check(bool(target),"scoped WinRT selection");
        nonce=broker->begin(*target,{1,3,4,0,0,0},true);
        const auto actual=broker->claimActivation(nonce);
        check(bool(actual),"authorized exact activation attempt");
        broker->completeActivation(nonce,38,broker->permission(*actual),h::Finish::unavailable);
        if(issueScope) authority->grant=std::make_shared<rw::Approval>(rw::Approval{broker,*actual,external,9});
    }
    std::unique_ptr<rw::Worker> worker() {
        return std::make_unique<rw::Worker>(std::make_unique<Context>(),std::make_unique<Operations>(trace),authority);
    }
    ~Scenario(){broker->cancel(nonce);}
};

int main() try {
#if defined(_WIN32) && defined(VOXGLEAM_ENABLE_WINDOWS_REVIEWED_CAPTURE_WORKER) && VOXGLEAM_ENABLE_WINDOWS_REVIEWED_CAPTURE_WORKER
    // Link the actual native factory. Neither case initializes an apartment.
    check(!rw::enterWindowsMta(std::make_shared<Authority>()) && !rw::enterWindowsMta({},true),"default inert");
#endif
    {
        Scenario missing(false);
        const auto worker=missing.worker();
        check(!worker->review(missing.broker,missing.nonce,{1,10,true}) && !missing.trace.reviews,"no trusted approval");
    }
    {
        Scenario real;
        const auto worker=real.worker();
        std::jthread alien([&]{
            if(worker->review(real.broker,real.nonce,{1,10,true})) std::terminate();
        });
        alien.join();
        check(!worker->review(real.broker,real.nonce,{1,10,false}) && !real.trace.reviews,"wrong/no gesture");
        check(!worker->take(real.broker,real.nonce),"no legacy route");
        const auto r=worker->review(real.broker,real.nonce,{1,10,true});
        check(r && r->format==stereo && real.trace.reviews==1 && !real.trace.takes,"review only");
        check(!worker->takeReviewed(real.broker,real.nonce,{1,10,true},1,1) &&
              !worker->takeReviewed(real.broker,real.nonce,{2,11,true},1,1) &&
              !worker->takeReviewed(real.broker,real.nonce,{2,10,true},1,2) &&
              !real.trace.takes,"distinct reviewed Record and explicit valid channel");
        auto capture=worker->takeReviewed(real.broker,real.nonce,{2,10,true},1,1);
        check(capture && capture->lease.sameOffer.input.monoChannel==1 && real.trace.takes==1,"same owner delivery");
        check(!worker->takeReviewed(real.broker,real.nonce,{3,10,true},1,1) && real.trace.takes==1,"one use");
        const auto& p=capture->port;
        t::Control ctl;
        check(worker->bindReviewedMix(*p,stereo,capture->lease,ctl) &&
              !worker->preparedMix(*p),"must bind exact port before inspect");
        (void)p->inspect();
        check(worker->preparedMix(*p)==stereo && real.trace.binds==1,"exact cached mask/format");
        real.trace.alteredCached=true;
        check(!worker->preparedMix(*p),"reject mask-only change");
        real.trace.alteredCached=false;
        real.authority->grant.reset();
        check(!worker->preparedMix(*p),"withdrawing scope invalidates cached format");
        real.broker->cancel(real.nonce);
        check(p->closeAndDrain()==t::raw::Drain::closedAndDrained,"actual owner close");
        capture.reset();
        check(real.broker->closedIssued(real.nonce,t::raw::Drain::closedAndDrained) && !real.trace.starts,
              "correct broker acknowledged, no audio");
    }
    {
        Scenario actual;
        auto external=*actual.authority->grant;
        const auto e=external.independentPolicy->read(external.exact);
        auto first=actual.broker->retainedAttempt(external.exact,e);
        const auto second=actual.broker->retainedAttempt(external.exact,e);
        check(first && second && first->live() && !first->ownerBound() &&
              actual.broker->phase()==h::Phase::ready && first->attempt()==actual.nonce &&
              first->catalog()==4 && first->incarnation()==3 && first->policyRevision()==9,
              "non-consuming observation of exact retained slot");
        external.exact.retainedIdentity={}; // same path, revisions, nonce; not the actual Offer
        check(!actual.broker->retainedAttempt(external.exact,e),"reconstructed Offer claims real scope");
        actual.authority->grant=std::make_shared<rw::Approval>(external);
        const auto restricted=actual.worker();
        check(!restricted->review(actual.broker,actual.nonce,{1,10,true}) && !actual.trace.reviews,
              "fabricated offer got to Windows format");
    }
    {
        Scenario actual,foreign;
        auto wrong=*foreign.authority->grant;
        wrong.issuer=actual.broker; // brokers may both have nonce 1 and the same physical path
        actual.authority->grant=std::make_shared<rw::Approval>(wrong);
        const auto restricted=actual.worker();
        check(!restricted->review(actual.broker,actual.nonce,{1,10,true}) && !actual.trace.reviews,
              "foreign exact-looking Offer was substituted");
    }
    {
        Scenario actual;
        auto wrong=*actual.authority->grant; // genuine identity with different device path
        const t::act::InterfaceRow row{L"wrong-capture-fake",t::act::Source::exactActiveCaptureInterface};
        t::act::InterfaceDirectory directory{std::span(&row,1)};
        wrong.exact.target=*directory.choose(1);
        actual.authority->grant=std::make_shared<rw::Approval>(wrong);
        const auto restricted=actual.worker();
        check(!restricted->review(actual.broker,actual.nonce,{1,10,true}) && !actual.trace.reviews,
              "copied attempt identity cannot authorize another interface");
    }
    {
        Scenario actual;
        const auto scope=actual.authority->grant;
        const auto evidence=scope->independentPolicy->read(scope->exact);
        const auto initial=actual.broker->retainedAttempt(scope->exact,evidence);
        const auto worker=actual.worker();
        check(initial && initial->live() && bool(worker->review(actual.broker,actual.nonce,{1,10,true})),
              "read-only observation did not consume the actual Review");
        check(!initial->live(),"pre-owner scope must expire when the owner is pinned");
        const auto owned=actual.broker->retainedAttempt(scope->exact,evidence);
        check(owned && owned->ownerBound() && owned->live(),"same owner scope");
        std::jthread different([&] {
            if(actual.broker->retainedAttempt(scope->exact,evidence)) std::terminate();
        });
        different.join();
        actual.broker->observe(actual.nonce,{actual.nonce,4,3,10,h::Access::allowed});
        check(!owned->live() && !actual.broker->retainedAttempt(scope->exact,evidence),
              "new policy revision invalidates the old retained scope");
    }
    {
        Scenario cancelledDuringRead;
        const auto proof=cancelledDuringRead.authority->grant;
        const auto e=proof->independentPolicy->read(proof->exact);
        cancelledDuringRead.owned->duringRead=[&] {cancelledDuringRead.broker->cancel(cancelledDuringRead.nonce);};
        check(!cancelledDuringRead.broker->retainedAttempt(proof->exact,e) &&
              cancelledDuringRead.broker->phase()==h::Phase::idle,
              "actual slot must be rechecked after the read-only issuer policy call");
    }
    {
        Scenario lostBetweenSources;
        const auto worker=lostBetweenSources.worker();
        lostBetweenSources.owned->duringRead=[&] {lostBetweenSources.external->value=h::Access::denied;};
        check(!worker->review(lostBetweenSources.broker,lostBetweenSources.nonce,{1,10,true}) &&
              !lostBetweenSources.trace.reviews,
              "independent policy changed during issuer scope read, never send SDK Review");
    }
    {
        Scenario quietRevoke;
        const auto proof=quietRevoke.authority->grant;
        const auto e=proof->independentPolicy->read(proof->exact);
        check(bool(quietRevoke.broker->retainedAttempt(proof->exact,e)),"valid original scope");
        ++quietRevoke.owned->revision;
        check(!quietRevoke.broker->retainedAttempt(proof->exact,e),"every use checks live issuer policy");
        ++quietRevoke.external->revision;
        check(!quietRevoke.broker->retainedAttempt(proof->exact,proof->independentPolicy->read(proof->exact)),
              "both current policy revisions must agree with the retained epoch");
        quietRevoke.selected.revoke();
        check(!quietRevoke.broker->retainedAttempt(proof->exact,e),"invalidated target not reselected");
    }
    {
        Scenario stale;
        const auto worker=stale.worker();
        stale.trace.revokeAfterReview=true;
        check(!worker->review(stale.broker,stale.nonce,{1,10,true}) &&
              stale.broker->phase()==h::Phase::idle && !stale.trace.takes,
              "independent policy withdrawal during a successful SDK review");
    }
    {
        Scenario replaced;
        const auto worker=replaced.worker();
        check(bool(worker->review(replaced.broker,replaced.nonce,{1,10,true})),"first scope");
        replaced.authority->grant=std::make_shared<rw::Approval>(*replaced.authority->grant);
        check(!worker->takeReviewed(replaced.broker,replaced.nonce,{2,10,true},1,1) &&
              !replaced.trace.takes,"new approval object cannot rearm old loan");
    }
    {
        Scenario wrong;
        const auto worker=wrong.worker();
        check(bool(worker->review(wrong.broker,wrong.nonce,{1,10,true})),"prepare wrong loan delivery test");
        wrong.trace.wrongOffer=true;
        check(!worker->takeReviewed(wrong.broker,wrong.nonce,{2,10,true},1,1) && wrong.trace.closed &&
              wrong.broker->phase()==h::Phase::idle && !wrong.trace.binds && !wrong.trace.starts,
              "invalid client metadata must be retired in its original owner");
    }
    std::puts("PASS Worker: scoped external grant, same owner, review then one-use Record, exact cached mask, "
              "withdrawal, invalid lease retired, no device or permission.");
} catch(const std::exception& e){std::fprintf(stderr,"FAIL %s\n",e.what());return 1;}
