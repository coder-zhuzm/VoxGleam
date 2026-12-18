// The positive scope, Windows ABI operation and callback are injected.
// This binary never starts a native Watch, requests Windows permission or
// calls ActivateAudioInterfaceAsync against a real device.
#include "core/recording/windows_capture_exact_diagnostic.hpp"
#include <cstdio>
#include <functional>
#include <stdexcept>
#include <thread>
#include <type_traits>
namespace d=voxgleam::recording::windows_capture_exact_diagnostic;
namespace c=d::consent;
namespace w=d::inventory;
namespace voxgleam::recording::windows_mic_consent {
struct LocalReviewFixture {
    static LocalReviewResult read(Ledger& l,const LocalReviewGesture& g,Context x) noexcept {
        return l.consumeLocalReview(g,x,[](const Port&,Context) noexcept {return true;});
    }
    static bool recheck(Ledger& l,Context x) noexcept {return l.observedAllowedNow(x);}
    static bool monitor(Ledger& l,Context x) noexcept {
        return l.owner() && l.context_==x && l.approved_ && l.port_->monitorCurrent();
    }
};
}
namespace {
using Trial=d::detail::Trial<w::SelectionKey>;
constexpr c::Context scope{7,8,9,10,11,12,13};
c::Time current;
c::Time now() noexcept {return current;}
void need(bool yes,const char* label) {if(!yes) throw std::runtime_error(label);}
struct Calls {
    unsigned requests{},reads{},submissions{},polls{};
    c::Access access{c::Access::allowed};
    bool done{},supply{true},unrevoked{true};
    std::function<void()> duringCheck,duringPoll,beforeDispatch;
};
class Permission final : public c::Port {
public:
    explicit Permission(Calls& calls) :calls_(calls) {}
    c::Launch start(const c::StartWindow& press) noexcept override {
        if(!press.claim()) return c::Launch::notStarted;
        ++calls_.requests;
        return c::Launch::pending;
    }
    std::optional<c::Terminal> poll() noexcept override {return c::Terminal{c::Access::allowed};}
    bool monitorCurrent() const noexcept override {return calls_.unrevoked;}
    c::Access check() noexcept override {
        ++calls_.reads;
        if(calls_.duringCheck) calls_.duringCheck();
        return calls_.access;
    }
private:
    Calls& calls_;
};
class Pending final : public d::detail::Attempt {
public:
    explicit Pending(Calls& calls) :calls_(calls) {}
    std::optional<d::Result> poll() noexcept override {
        ++calls_.polls;
        if(calls_.duringPoll) calls_.duringPoll();
        return calls_.done?std::optional{d::Result::requestedInterfaceReturnedAndReleased}:std::nullopt;
    }
private:
    Calls& calls_;
};
struct Rig {
    w::WatchEpoch watch;
    std::vector<w::Row> rows;
    Trial trial{&now};
    Calls calls;
    Rig() {
        current={};
        if(watch.acceptingInitialAddition()) watch.added({L"fixture-id-A",L"same name",true,true});
        if(watch.acceptingInitialAddition()) watch.added({L"fixture-id-B",L"same name",true,true});
        watch.enumerationCompleted();
        rows=watch.rows();
        need(rows.size()==2,"fixture rows");
        trial.present(visit(1));
    }
    Trial::Visit visit(c::Id n,std::size_t slot=0) {return {scope,n,watch.pin(rows.at(slot)).value()};}
    void arm() {
        auto press=trial.beginAppRequest(true);
        need(press && trial.submitAppRequest(*press,std::make_unique<Permission>(calls)),"initial app request");
        need(!poll(),"first request generated an activation receipt");
    }
    bool start(bool direct=true) noexcept {
        return trial.testSelected(direct,c::LocalReviewFixture::read,c::LocalReviewFixture::monitor,
                     [&](const auto& row,c::Context used,const auto& finalCheck)
                     noexcept -> std::unique_ptr<d::detail::Attempt> {
            if(calls.beforeDispatch) calls.beforeDispatch();
            if(used!=scope || !finalCheck() || !row.live()) return {};
            ++calls.submissions;
            return calls.supply?std::unique_ptr<Pending>(new(std::nothrow) Pending(calls)):nullptr;
        });
    }
    std::optional<d::Result> poll() noexcept {return trial.poll(c::LocalReviewFixture::recheck);}
};
}

int main() try {
    static_assert(!std::is_constructible_v<d::NativeTrial::Visit,Trial::Visit>);
    {
        // Can construct the adapter without starting any Windows interaction.
        d::NativeTrial native;
        native.present(std::nullopt);
        need(!native.beginAppRequest(true) && !native.testSelectedOnExplicitAction(true) &&
             !native.poll(),"native profile admitted an empty scope");
    }
    {
        Rig r;
        need(!r.start() && !r.start(false),"test without prior app permission");
        r.arm();
        bool other{};
        std::jthread foreign([&]{other=r.start();});
        foreign.join();
        need(!other && !r.start(false) && r.calls.submissions==0,"ambient/foreign launch");
        need(r.start() && !r.start() && !r.trial.beginAppRequest(true) &&
             r.calls.requests==1 && r.calls.reads==1 && r.calls.submissions==1,"no single pending attempt");
        r.calls.done=true;
        need(r.poll()==d::Result::requestedInterfaceReturnedAndReleased &&
             !r.poll() && r.calls.reads==2 && r.calls.requests==1,"bad final recheck or duplicate delivery");
    }
    {
        Rig r;
        r.arm();
        r.calls.access=c::Access::denied;
        need(!r.start() && !r.calls.submissions,"denied status still allowed native boundary");
    }
    {
        Rig r;
        r.arm();
        r.calls.duringCheck=[&]{r.watch.revoke();};
        need(!r.start() && !r.calls.submissions,"watch revoked in preflight still allowed native boundary");
    }
    {
        Rig r;
        r.arm();
        r.calls.duringCheck=[&]{current+=std::chrono::milliseconds(750);};
        need(!r.start() && !r.calls.submissions,"late distinct gesture submitted");
    }
    {
        Rig r;
        r.arm();
        r.calls.beforeDispatch=[&]{r.calls.unrevoked=false;};
        need(!r.start() && !r.calls.submissions && r.calls.reads==1,
             "known permission loss after fresh read crossed final OS submit boundary");
    }
    {
        Rig r;
        r.arm();
        need(r.start(),"start before ABA");
        r.trial.present(r.visit(2,1));
        r.trial.present(r.visit(3,0));
        r.calls.done=true;
        need(!r.poll() && r.calls.reads==1 && !r.start(),"old proof crossed replacement/ABA");
    }
    {
        Rig r;
        r.arm();
        need(r.start(),"start before revocation");
        r.calls.done=true;
        r.calls.duringPoll=[&]{r.watch.revoke();};
        need(!r.poll() && r.calls.reads==1,"watch expired while polling receipt");
    }
    {
        Rig r;
        r.arm();
        need(r.start(),"start before reentrant ordinary leave");
        r.calls.done=true;
        r.calls.duringCheck=[&]{r.trial.present(std::nullopt);};
        need(!r.poll() && r.calls.reads==2,"leave during final fresh read published result");
    }
    {
        Rig r;
        r.arm();
        need(r.start(),"start before pending expiration");
        current+=std::chrono::seconds(10);
        need(r.poll()==d::Result::expired && !r.poll() && !r.start(),"expired pending treated as a second launch");
        r.calls.done=true;
        need(!r.poll(),"late attempt re-published expired result");
    }
    need(d::verification::originalOperationFixture(),"COM fixture trusted callback or leaked/used client");
    std::puts("PASS bound explicit diagnostic: runtime fixture uses only original operation, releases client, calls no stream methods and publishes nothing stale");
    return 0;
} catch(const std::exception& e) {
    std::fprintf(stderr,"FAIL %s\n",e.what());
    return 1;
}
