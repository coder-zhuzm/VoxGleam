// Fake permission and fake COM cookie owner; never call native activation,
// Windows permission APIs, device inventory, or transport audio services.
#include "core/recording/windows_input_handoff.hpp"
#include <array>
#include <iostream>
#include <stdexcept>
#include <thread>
using namespace voxgleam::recording;
using namespace windows_input_handoff;
namespace {
const std::array selected{act::InterfaceRow{L"exact-capture-test",act::Source::exactActiveCaptureInterface}};
const std::array alternate{act::InterfaceRow{L"other-capture-test",act::Source::exactActiveCaptureInterface}};
constexpr raw::Choice input{7,14,21,48000,2,1},replacement{8,15,22,48000,2,1};
void need(bool ok,const char* why){if(!ok) throw std::runtime_error(why);}
struct Source final:PermissionSource {
    std::atomic<Access> current{Access::unknown};
    std::atomic<Id> revision{1},wrong{},wrongRow{};
    Broker* cancelOnRead{};
    Broker* changeOnRead{};
    Evidence read(const Offer& request) noexcept override {
        if (auto* revoke=std::exchange(cancelOnRead,nullptr)) revoke->cancel(request.nonce);
        const Evidence snapshot{request.nonce+wrong.load(),request.input.catalog,request.input.incarnation+wrongRow.load(),
                                revision.load(),current.load()};
        if (auto* changed=std::exchange(changeOnRead,nullptr)) {
            auto notified=snapshot;
            notified.policyRevision=++revision;
            changed->observe(request.nonce,notified);
        }
        return snapshot;
    }
};
struct Cookies final:CookieOwner {
    std::atomic<unsigned> removed{};
    std::atomic<Cookie> last{};
    std::atomic_bool fail{};
    bool revoke(Cookie cookie) noexcept override {
        last=cookie; ++removed;
        return !fail.load();
    }
};
}
int main() try {
    auto cookies=std::make_shared<Cookies>();
    auto policy=std::make_shared<Source>();
    act::InterfaceDirectory directory(selected),nextDirectory(alternate);
    const auto capture=directory.choose(1);
    const auto other=nextDirectory.choose(1);
    need(capture && other,"select exact capture metadata");
    Broker off(cookies,policy);
    need(!off.begin(*capture,input,true) && off.phase()==Phase::idle,"default off");
    Broker bridge(cookies,policy,true);
    need(!bridge.begin(*capture,input,false) && !bridge.claimActivation(1),"no ambient activation");

    auto id=bridge.begin(*capture,input,true);
    auto activation=bridge.claimActivation(id);
    need(activation && activation->target.pathForActivation()==L"exact-capture-test" &&
         !bridge.claimActivation(id) && !bridge.begin(*other,replacement,true),"one exact claimed operation");
    // This is the last broker gate the native submitter uses before
    // ActivateAudioInterfaceAsync. Count synthetic submissions only.
    unsigned submissions=0;
    auto submit=[&]{if (bridge.maySubmit(id)) ++submissions;};
    submit();
    need(!submissions,"unknown consent reached the activation submit boundary");
    const auto unknown=policy->read(*activation);
    need(!bridge.mayRegister(id,unknown),"successful activation not proof of permission");
    bridge.completeActivation(id,0,unknown,Finish::unavailable);
    need(bridge.phase()==Phase::idle && !bridge.claimStart(id,true),"unknown permission handed off");

    auto deniedSubmit=[&](const char* why){
        id=bridge.begin(*capture,input,true);
        need(bridge.claimActivation(id).has_value(),"expected isolated offer");
        submit(); need(!submissions,why);
        bridge.completeActivation(id,0,{},Finish::unavailable);
    };
    policy->current=Access::denied; deniedSubmit("denied consent reached submission");
    policy->current=Access::allowed;
    policy->wrong=1; deniedSubmit("wrong attempt reached submission"); policy->wrong=0;
    policy->wrongRow=1; deniedSubmit("wrong row reached submission"); policy->wrongRow=0;
    policy->revision=0; deniedSubmit("unversioned consent reached submission"); policy->revision=1;
    policy->cancelOnRead=&bridge; deniedSubmit("cancel during recheck reached submission");
    policy->changeOnRead=&bridge; deniedSubmit("stale read overrode a newer allowed notification");
    {
        act::InterfaceDirectory gone(selected);
        id=bridge.begin(*gone.choose(1),input,true);
        need(bridge.claimActivation(id).has_value(),"expected live offer before unplug");
        gone.revoke(); submit(); need(!submissions,"unplugged target reached submission");
        bridge.completeActivation(id,0,{},Finish::discarded);
    }
    // A newer allowed epoch does not resurrect an old operation, even
    // if a callback already holds a cookie and the label reads allowed.
    id=bridge.begin(*capture,input,true); activation=bridge.claimActivation(id);
    submit(); submit(); need(submissions==1,"duplicate or missing authorized submit");
    ++policy->revision;
    auto newer=policy->read(*activation);
    need(!bridge.mayRegister(id,newer),"new allowed epoch borrowed old activation");
    bridge.completeActivation(id,11,newer,Finish::expired);
    need(bridge.phase()==Phase::idle && cookies->removed==1 && cookies->last==11,
         "retained stale activation cookie");
    cookies->removed=0; policy->revision=1;
    id=bridge.begin(*capture,input,true);
    activation=bridge.claimActivation(id);
    policy->wrong=1;
    need(!bridge.mayRegister(id,policy->read(*activation)),"different operation evidence");
    policy->wrong=0;
    submit(); need(submissions==2,"fresh matching grant did not submit exactly once");
    auto evidence=policy->read(*activation);
    need(bridge.mayRegister(id,evidence),"trusted still-live grant not accepted");
    bridge.completeActivation(id,42,evidence,Finish::none);
    need(bridge.phase()==Phase::ready && !bridge.claimStart(id,false),"consent is not Start");
    policy->revision=2;
    need(!bridge.claimStart(id,true) && bridge.phase()==Phase::idle &&
         cookies->removed==1 && cookies->last==42,"policy changed before Start");
    const auto stale=id;
    id=bridge.begin(*other,replacement,true);
    activation=bridge.claimActivation(id);
    bridge.completeActivation(stale,50,evidence,Finish::none);
    need(bridge.phase()==Phase::opening && cookies->removed==2 && cookies->last==50,"stale cookie replaced pending exact client");
    auto current=policy->read(*activation);
    bridge.completeActivation(id,51,current,Finish::none);
    auto transfer=bridge.claimStart(id,true);
    need(transfer && transfer->sameOffer.input==replacement && transfer->exactCookie==51 &&
         transfer->sameOffer.target.pathForActivation()==L"other-capture-test" && !bridge.claimStart(id,true),
         "one Start transfers same client and choice, no second take");
    // Fake the COM worker obtaining a local reference and revoking global
    // state; production does so before declaring the pointer usable.
    need(cookies->revoke(transfer->exactCookie),"fake revoke");
    auto issued=bridge.completeStart(*transfer,true,true);
    need(issued && issued->sameOffer.nonce==id && issued->currentAccess->load()==Access::allowed &&
         bridge.phase()==Phase::issued && !bridge.begin(*capture,input,true),"exclusive handoff");
    current.access=Access::denied;
    bridge.observe(id,current);
    need(issued->currentAccess->load()==Access::denied && !bridge.closedIssued(id,raw::Drain::unknown) &&
         bridge.phase()==Phase::issued,"close/status falsely unlocks or privacy didn't revoke");
    need(bridge.closedIssued(id,raw::Drain::closedAndDrained),"known owner closure");
    need(!bridge.closedIssued(id,raw::Drain::closedAndDrained),"close receipt replay");

    id=bridge.begin(*capture,input,true);
    activation=bridge.claimActivation(id);
    evidence=policy->read(*activation);
    bridge.cancel(id);
    need(bridge.phase()==Phase::opening && !bridge.maySubmit(id) &&
         !bridge.begin(*other,replacement,true),"pending OS callback remains owned but cancelled");
    std::jthread late([&]{bridge.completeActivation(id,53,evidence,Finish::none);});
    late.join();
    need(bridge.phase()==Phase::idle && cookies->last==53 && !bridge.claimStart(id,true),"late success leaked client after cancel");
    id=bridge.begin(*capture,input,true);
    activation=bridge.claimActivation(id);
    evidence=policy->read(*activation);
    bridge.completeActivation(id,54,evidence,Finish::none);
    directory.revoke();
    bridge.observe(id,evidence); // topology owner immediately invalidates
    need(bridge.phase()==Phase::idle && cookies->last==54 && !bridge.claimStart(id,true),"removed target leaked retained interface");

    id=bridge.begin(*other,replacement,true);
    activation=bridge.claimActivation(id);
    evidence=policy->read(*activation);
    bridge.completeActivation(id,55,evidence,Finish::none);
    transfer=bridge.claimStart(id,true);
    need(transfer.has_value(),"expect one resolving client");
    policy->current=Access::unknown;
    need(cookies->revoke(55) && !bridge.completeStart(*transfer,true,true) &&
        bridge.phase()==Phase::idle,"permission changed during resolve");
    policy->current=Access::allowed;

    id=bridge.begin(*other,replacement,true);
    activation=bridge.claimActivation(id);
    evidence=policy->read(*activation);
    bridge.completeActivation(id,56,evidence,Finish::none);
    transfer=bridge.claimStart(id,true);
    need(transfer.has_value(),"last transfer");
    cookies->fail=true;
    need(!cookies->revoke(56) && !bridge.completeStart(*transfer,true,false) &&
         bridge.phase()==Phase::quarantined && !bridge.begin(*other,replacement,true),"unconfirmed revoke must quarantine");
    std::cout<<"PASS distinct authorization and Start, same exact returned client, fresh bound permission, single GIT delivery, revoke/late cancellation, hot-unplug and failed retirement quarantine\n";
} catch(const std::exception& e) {
    std::cerr<<"FAIL "<<e.what()<<'\n'; return 1;
}
