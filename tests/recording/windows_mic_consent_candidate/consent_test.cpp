// The simulated port never performs WinRT calls and cannot open a device.
#include "core/recording/windows_mic_consent_candidate.hpp"
#include <cstdlib>
#include <functional>
#include <iostream>
#include <string_view>
using namespace voxgleam::recording::windows_mic_consent;
using namespace std::chrono_literals;
namespace {
Time fakeNow{};
Time now() noexcept {return fakeNow;}
constexpr Context a{1,2,3,4,5,6,7};
constexpr Context b{1,2,3,4,5,8,7};
void require(bool ok,int line) {
    if (!ok) {std::cerr<<"FAIL line "<<line<<'\n';std::exit(1);}
}
#define NEED(...) require(static_cast<bool>((__VA_ARGS__)),__LINE__)
template<class T> T get(std::optional<T> value) {NEED(value);return *value;}
struct State {
    unsigned starts{},polls{},checks{},released{};
    bool watched=true,skipClaim=false,tryTwice=false, secondClaim=false;
    Launch response{Launch::pending};
    Access checkResult{Access::allowed};
    std::optional<Terminal> terminal;
    std::function<void()> beforeClaim,whilePoll,whileCheck;
};
class Simulated final : public Port {
public:
    explicit Simulated(std::shared_ptr<State> state) :s_(std::move(state)) {}
    ~Simulated() override {++s_->released;}
    Launch start(const StartWindow& key) noexcept override {
        if (s_->beforeClaim) s_->beforeClaim();
        if (!s_->skipClaim && !key.claim()) return Launch::notStarted;
        if (s_->tryTwice) s_->secondClaim=key.claim();
        ++s_->starts;
        return s_->response;
    }
    std::optional<Terminal> poll() noexcept override {
        ++s_->polls;
        if (s_->whilePoll) s_->whilePoll();
        return std::exchange(s_->terminal,std::nullopt);
    }
    bool monitorCurrent() const noexcept override {return s_->watched;}
    Access check() noexcept override {
        ++s_->checks;
        if (s_->whileCheck) s_->whileCheck();
        return s_->checkResult;
    }
private:
    std::shared_ptr<State> s_;
};
std::unique_ptr<Port> make(const std::shared_ptr<State>& p) {return std::make_unique<Simulated>(p);}
bool start(Ledger& l,Context c,const std::shared_ptr<State>& p) {
    const auto g=l.explicitPress(c,true);
    return g && l.submit(*g,c,make(p));
}
void allow(Ledger& l,const std::shared_ptr<State>& p) {
    p->terminal=Terminal{Access::allowed}; l.tick();
}
void idleAndFresh() {
    Ledger l(now);auto p=std::make_shared<State>();p->tryTwice=true;
    l.enter({}); NEED(!l.explicitPress(a,true));
    l.enter(a); NEED(!l.explicitPress(a,false) && !l.observedAllowedNow(a));
    const auto old=get(l.explicitPress(a,true));
    const auto g=get(l.explicitPress(a,true));
    NEED(!l.submit(old,a,make(p)) && !p->starts);
    NEED(!l.submit(g,b,make(p)) && !p->starts);
    NEED(l.submit(g,a,make(p)) && p->starts==1 && !p->secondClaim);
    NEED(!l.submit(g,a,make(p)) && !l.observedAllowedNow(a) && !p->checks);
    allow(l,p);
    NEED(l.phase()==Phase::eligibleForRead && !l.observedAllowedNow(b) && !p->checks);
    NEED(l.observedAllowedNow(a) && p->checks==1);
    NEED(l.observedAllowedNow(a) && p->checks==2);
    NEED(l.explicitPress(a,true) && !l.observedAllowedNow(a));
}
void age() {
    Ledger l(now);auto p=std::make_shared<State>();l.enter(a);
    auto g=get(l.explicitPress(a,true));
    fakeNow+=750ms;
    NEED(!l.submit(g,a,make(p)) && !p->starts);
    g=get(l.explicitPress(a,true));
    p->beforeClaim=[] {fakeNow+=751ms;};
    NEED(!l.submit(g,a,make(p)) && !p->starts); // setup work used up the click window
    p->beforeClaim={};
    g=get(l.explicitPress(a,true));
    fakeNow-=1ms;
    NEED(!l.submit(g,a,make(p)) && !p->starts);
    NEED(start(l,a,p));
    fakeNow+=45s;
    NEED(l.phase()==Phase::retiring && !l.explicitPress(a,true));
    allow(l,p);
    NEED(l.phase()==Phase::idle && !l.observedAllowedNow(a) && !p->checks);
    NEED(start(l,a,p));allow(l,p);
    fakeNow+=30s;
    NEED(l.phase()==Phase::idle && !l.observedAllowedNow(a) && !p->checks);
}
void denial() {
    for (const auto status: {Access::unknown,Access::denied,Access::promptRequired,Access::notDeclared}) {
        Ledger l(now);auto p=std::make_shared<State>();l.enter(a);
        NEED(start(l,a,p));p->terminal=Terminal{status};l.tick();
        NEED(!l.observedAllowedNow(a)&&!p->checks);
        allow(l,p); // unrelated/late success cannot resuscitate the denied attempt
        NEED(!l.observedAllowedNow(a));
        NEED(start(l,a,p));allow(l,p);
        p->checkResult=status;
        NEED(!l.observedAllowedNow(a) && p->checks==1);
        p->checkResult=Access::allowed;
        NEED(!l.observedAllowedNow(a) && p->checks==1);
    }
}
void owners() {
    Ledger l(now);auto old=std::make_shared<State>();auto newer=std::make_shared<State>();
    l.enter(a); NEED(start(l,a,old));
    l.leave(); l.enter(b);
    NEED(l.phase()==Phase::retiring && !l.explicitPress(b,true) && !l.observedAllowedNow(a));
    allow(l,old);
    NEED(l.phase()==Phase::idle && !l.observedAllowedNow(b));
    NEED(start(l,b,newer)); allow(l,newer);
    NEED(!l.observedAllowedNow(a) && l.observedAllowedNow(b) && newer->checks==1 && !old->checks);
    l.cancel();
    NEED(!l.observedAllowedNow(b));
    NEED(start(l,b,newer)); l.shutdown(); allow(l,newer);
    l.enter(b); NEED(!l.explicitPress(b,true) && !l.observedAllowedNow(b));
    // Wrong-thread action cannot mint a click or inspect the accepted state.
    Ledger other(now);other.enter(a);
    std::atomic_bool rejected{};
    std::thread w([&]{rejected=!other.explicitPress(a,true) && !other.observedAllowedNow(a);});w.join();
    NEED(rejected);
}
void monitor() {
    Ledger l(now);l.enter(a);
    auto old=std::make_shared<State>();
    NEED(start(l,a,old));
    old->watched=false;
    allow(l,old); NEED(!l.observedAllowedNow(a));
    auto newer=std::make_shared<State>();
    NEED(start(l,a,newer));allow(l,newer);
    newer->whileCheck=[&]{newer->watched=false;};
    NEED(!l.observedAllowedNow(a) && newer->checks==1);
    newer->watched=true; // a monitor event cannot turn into authorization
    NEED(!l.observedAllowedNow(a));
}
void uncertainty() {
    Ledger l(now);l.enter(a);auto p=std::make_shared<State>();p->response=Launch::uncertain;
    NEED(!start(l,a,p) && l.phase()==Phase::retiring);
    l.tick();
    NEED(!l.explicitPress(a,true));
    allow(l,p);NEED(l.phase()==Phase::idle && !l.observedAllowedNow(a));
    p->response=Launch::pending;p->skipClaim=true;
    NEED(!start(l,a,p) && l.phase()==Phase::retiring);
    allow(l,p);NEED(!l.observedAllowedNow(a));
}
void reentrant() {
    Ledger l(now);l.enter(a);auto p=std::make_shared<State>();
    p->beforeClaim=[&]{l.leave();l.enter(a);NEED(!l.explicitPress(a,true));};
    NEED(!start(l,a,p) && !p->starts); // old view used the same public generations
    p->beforeClaim={};
    NEED(start(l,a,p));
    p->whilePoll=[&]{l.enter(b);l.enter(a);};
    allow(l,p);
    NEED(!l.observedAllowedNow(a));
    p->whilePoll={};NEED(start(l,a,p)); allow(l,p);
    p->whileCheck=[&]{
        const auto count=p->released;
        l.leave();l.enter(a);
        NEED(p->released==count); // keep exact object alive while COM may dispatch
        NEED(!l.explicitPress(a,true) && !l.observedAllowedNow(a));
    };
    NEED(!l.observedAllowedNow(a) && p->checks==1 && l.phase()==Phase::idle);
}
}
int main(int argc,char** argv) {
    if (argc!=2) return 1;
    const std::string_view key(argv[1]);
    if (key=="fresh") idleAndFresh();
    else if (key=="age") age();
    else if (key=="denial") denial();
    else if (key=="owners") owners();
    else if (key=="monitor") monitor();
    else if (key=="uncertainty") uncertainty();
    else if (key=="reentrant") reentrant();
    else return 1;
    std::cout<<"PASS developer consent "<<key<<" (fake port only, no Windows capability or audio)\n";
}
