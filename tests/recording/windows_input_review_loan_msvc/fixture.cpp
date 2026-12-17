// Pure fake cookie/format/policy only. Running this executable never calls
// the SDK-backed code that is compiled and linked alongside it on Windows.
#include "core/recording/windows_input_handoff.hpp"
#include <array>
#include <atomic>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace h=voxgleam::recording::windows_input_handoff;
namespace a=h::act;
namespace r=h::raw;
namespace {
constexpr h::ReviewFormat mix{48000,2,3}, incompatible{48000,2,0x30};
constexpr r::Choice chosen{7,14,21,0,0,0};
constexpr h::Id view=35;
void need(bool ok,const char* reason) {if (!ok) throw std::runtime_error(reason);}
struct Policy final:h::PermissionSource {
    std::atomic<h::Access> access{h::Access::allowed};
    std::atomic<h::Id> revision{9};
    h::Evidence read(const h::Offer& o) noexcept override {
        return {o.nonce,o.input.catalog,o.input.incarnation,revision.load(),access.load()};
    }
};
struct FakeCapture {
    unsigned reads{};
    h::ReviewFormat layout{mix};
    bool local{};
    h::ReviewFormat getMix() noexcept { ++reads; return layout; }
};
struct Cookies final:h::CookieOwner {
    FakeCapture exact,wrong;
    static constexpr h::Cookie good=31,other=32;
    std::atomic<unsigned> revokes{};
    std::atomic<h::Cookie> last{};
    bool fail{};
    bool revoke(h::Cookie c) noexcept override {
        last=c;
        ++revokes;
        return !exact.local && !wrong.local && !fail;
    }
    class Local {
    public:
        explicit Local(FakeCapture& synth) :synth_(synth) {
            need(!synth_.local,"simultaneous local reference");
            synth_.local=true;
        }
        ~Local(){synth_.local=false;}
        FakeCapture& operator*() {return synth_;}
    private:
        FakeCapture& synth_;
    };
    [[nodiscard]] Local fromGlobal(h::Cookie c) {
        need(c==good || c==other,"unexpected cookie");
        return Local(c==good?exact:wrong);
    }
};
h::ReviewAction press(h::Id action,h::Id onView=view) {return {action,onView,true};}
h::Id activated(h::Broker& b,const a::Target& target,h::Cookie c=Cookies::good) {
    const auto id=b.begin(target,chosen,true);
    const auto native=b.claimActivation(id);
    need(native.has_value(),"expected an exact pending activation");
    const auto ok=b.permission(*native);
    need(b.mayRegister(id,ok),"expected a trusted permission");
    b.completeActivation(id,c,ok,h::Finish::failed);
    need(b.phase()==h::Phase::ready,"exact interface not retained");
    return id;
}
std::optional<h::FormatReview> review(h::Broker& b,Cookies& cookies,h::Id id,h::Id gesture) {
    const auto loan=b.claimReview(id,press(gesture));
    if (!loan || !b.loanCurrent(*loan)) return {};
    h::ReviewFormat parsed;
    {
        auto held=cookies.fromGlobal(loan->held.exactCookie);
        parsed=(*held).getMix();
    }
    return b.completeReview(*loan,parsed);
}
}
int main() try {
    auto cookies=std::make_shared<Cookies>();
    auto policy=std::make_shared<Policy>();
    const std::array rows{a::InterfaceRow{L"authoritative-test-interface",a::Source::exactActiveCaptureInterface}};
    a::InterfaceDirectory devices(rows);
    const auto target=devices.choose(1);
    need(target.has_value(),"fake selector");
    h::Broker old(cookies,policy,true);
    const auto legacy=activated(old,*target);
    need(!old.claimReview(legacy,press(1)) && old.phase()==h::Phase::ready,"review enabled by default");
    old.cancel(legacy);

    h::Broker b(cookies,policy,true,h::ReviewMode::required);
    auto id=activated(b,*target);
    const auto baseline=cookies->revokes.load();
    need(!b.claimStart(id,true) && !b.claimReviewedStart(id,press(2),1,0) &&
         !b.claimReview(id,{1,view,false}) && !cookies->exact.reads,"ambient or unreviewed Start");
    auto loan=b.claimReview(id,press(1));
    need(loan && loan->held.exactCookie==Cookies::good && loan->held.sameOffer.nonce==id &&
         loan->held.sameOffer.target.pathForActivation()==L"authoritative-test-interface" &&
         !b.claimReview(id,press(2)) && b.loanCurrent(*loan) &&
         !b.claimReviewedStart(id,press(2),1,0),"lost exact binding or concurrent attempt admitted");
    auto impostor=*loan;
    impostor.held.exactCookie=Cookies::other;
    need(!b.loanCurrent(impostor) && !b.completeReview(impostor,mix),"different GIT identity changed the review");
    std::atomic_bool wrongOwnerWorked{};
    std::jthread other([&]{ wrongOwnerWorked=b.loanCurrent(*loan) || bool(b.completeReview(*loan,mix)); });
    other.join();
    need(!wrongOwnerWorked,"borrow allowed on a different owner thread");
    h::ReviewFormat actual;
    {
        auto held=cookies->fromGlobal(loan->held.exactCookie);
        actual=(*held).getMix();
    }
    const auto proof=b.completeReview(*loan,actual);
    need(proof && proof->gesture==1 && proof->format==mix && b.phase()==h::Phase::reviewed &&
         cookies->revokes==baseline && cookies->wrong.reads==0 &&
         loan->scopedPermission->load()==h::Access::denied &&
         !b.claimStart(id,true) && !b.claimReviewedStart(id,press(1),1,0),
         "review already consumed client, leaked access or became Start");
    need(!b.claimReviewedStart(id,press(2),1,{}) &&
         !b.claimReviewedStart(id,press(2),1,1) &&
         !b.claimReviewedStart(id,press(3),1,2),"missing/out-of-range/old channel action admitted");
    auto start=b.claimReviewedStart(id,press(4),1,1);
    need(start && start->exact.exactCookie==loan->held.exactCookie && start->expected==mix &&
         b.loanCurrent(start->inspect) && !b.claimReviewedStart(id,press(5),1,1),
         "reviewed Start changed cookie or admitted two Starts");
    {
        auto same=cookies->fromGlobal(start->exact.exactCookie);
        need((*same).getMix()==start->expected,"Record did not recheck the same object");
    }
    auto live=b.completeStart(start->exact,true,cookies->revoke(start->exact.exactCookie));
    need(live && live->sameOffer.input==r::Choice{7,14,21,48000,2,1} &&
         b.closedIssued(id,r::Drain::closedAndDrained),"reviewed exact configuration not handed off/drained");

    id=activated(b,*target,Cookies::good);
    loan=b.claimReview(id,press(1));
    need(loan.has_value(),"review after a closed recording");
    auto prior=cookies->revokes.load();
    {
        auto held=cookies->fromGlobal(loan->held.exactCookie);
        auto lost=b.permission(loan->held.sameOffer);
        lost.access=h::Access::denied;
        std::jthread revoke([&]{b.observe(id,lost);});
        revoke.join();
        need(!b.loanCurrent(*loan) && !b.begin(*target,chosen,true) &&
             cookies->revokes==prior && loan->scopedPermission->load()==h::Access::denied,
             "cancellation failed to invalidate or retired GIT before local return");
        actual=(*held).getMix(); // simulated late OS reply, cannot authorize
    }
    need(!b.completeReview(*loan,actual) && cookies->revokes==prior+1 &&
         b.phase()==h::Phase::idle && cookies->last==Cookies::good,"cancelled loan survived temporary reference release");

    id=activated(b,*target);
    need(review(b,*cookies,id,1).has_value(),"review before stale view");
    need(!b.claimReviewedStart(id,press(2,view+1),1,0) &&
         b.phase()==h::Phase::idle && b.last()==h::Finish::expired,"a different view silently restarted");

    id=activated(b,*target);
    need(review(b,*cookies,id,1).has_value(),"review before epoch change");
    ++policy->revision;
    need(!b.claimReviewedStart(id,press(2),1,0) && b.phase()==h::Phase::idle,
         "policy epoch changed before Record but still allowed");
    id=activated(b,*target);
    need(review(b,*cookies,id,1).has_value(),"review before format change");
    start=b.claimReviewedStart(id,press(2),1,0);
    need(start.has_value(),"before rechecking runtime format");
    cookies->exact.layout=incompatible; // same rate and channel count; different layout
    bool equal=false;
    {
        auto local=cookies->fromGlobal(start->exact.exactCookie);
        equal=(*local).getMix()==start->expected;
    }
    need(!equal && !b.completeStart(start->exact,equal,cookies->revoke(start->exact.exactCookie)) &&
         b.phase()==h::Phase::returning && !b.begin(*target,chosen,true) &&
         b.rejectedStartReturned(start->exact) && b.phase()==h::Phase::idle,
         "layout change admitted or not held until confirmed local release");
    cookies->exact.layout=mix;

    id=activated(b,*target);
    need(review(b,*cookies,id,1).has_value(),"review before losing permission during handoff");
    start=b.claimReviewedStart(id,press(2),1,0);
    need(start.has_value(),"want reviewed Start");
    policy->access=h::Access::unknown;
    need(!b.completeStart(start->exact,true,cookies->revoke(start->exact.exactCookie)) &&
         b.phase()==h::Phase::returning && !b.begin(*target,chosen,true) &&
         b.rejectedStartReturned(start->exact),"post-read unknown grant admitted");
    policy->access=h::Access::allowed;

    id=activated(b,*target);
    need(review(b,*cookies,id,1).has_value(),"fresh review before early cancel");
    b.cancel(id);
    need(b.phase()==h::Phase::idle && !b.claimReviewedStart(id,press(2),1,0),"cancelled review reused");
    id=activated(b,*target);
    loan=b.claimReview(id,press(1));
    need(loan.has_value(),"loan before loss/revoke failure");
    devices.revoke();
    cookies->fail=true;
    need(!b.loanCurrent(*loan) && !b.completeReview(*loan,mix) &&
         b.phase()==h::Phase::quarantined && !b.begin(*target,chosen,true),
         "target disappeared/unknown native revoke was reported as closed");
    std::cout<<"PASS same GIT capture identity across read-only format review and separate Start; revocation, stale view/epoch, changed mix, wrong owner, invalid channel, deferred return and failed retirement\n";
} catch(const std::exception& e) {
    std::cerr<<"FAIL "<<e.what()<<'\n';
    return 1;
}
