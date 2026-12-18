// Only injected catalog, permission and completion in this executable.
// The native GUI target is compile/link checked separately, never executed here.
#include "diagnostic_view.hpp"
#include <cstdio>
#include <stdexcept>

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
namespace app=voxgleam_capture_diagnostic_app;
namespace ju=juce;
namespace inv=app::inv;
namespace diag=app::diag;
namespace c=diag::consent;
using c::Id;
void need(bool pass,const char* why) {if(!pass)throw std::runtime_error(why);}
struct Calls {
    unsigned scans{},requests{},tests{},checks{},completed{};
    bool appDone{},exactDone{},allowed{true},foreground{true},guardedDuringStart{};
};
class Permission final : public c::Port {
public:
    using Probe=bool(*)(void*) noexcept;
    Permission(Calls& calls,Probe probe,void* scope):observed_(calls),probe_(probe),scope_(scope) {}
    c::Launch start(const c::StartWindow& action) noexcept override {
        if(!action.claim()) return c::Launch::notStarted;
        ++observed_.requests;
        observed_.guardedDuringStart=probe_ && probe_(scope_);
        return c::Launch::pending;
    }
    std::optional<c::Terminal> poll() noexcept override {
        if(!observed_.appDone) return {};
        return c::Terminal{observed_.allowed?c::Access::allowed:c::Access::denied};
    }
    bool monitorCurrent() const noexcept override {return observed_.foreground;}
    c::Access check() noexcept override {
        ++observed_.checks;
        return observed_.allowed?c::Access::allowed:c::Access::denied;
    }
private:
    Calls& observed_;
    Probe probe_{};
    void* scope_{};
};
class Pending final : public diag::detail::Attempt {
public:
    explicit Pending(Calls& calls):observed_(calls) {}
    std::optional<diag::Result> poll() noexcept override {
        if(!observed_.exactDone) return {};
        ++observed_.completed;
        return diag::Result::requestedInterfaceReturnedAndReleased;
    }
private:
    Calls& observed_;
};
class FakeActions final : public app::Actions {
    using Trial=diag::detail::Trial<inv::SelectionKey>;
public:
    Calls calls;
    bool available() const noexcept override {return true;}
    bool foreground(void* owner) const noexcept override {return owner && calls.foreground;}
    bool refresh() noexcept override try {
        ++calls.scans;
        watch=std::make_unique<inv::WatchEpoch>();
        if(watch->acceptingInitialAddition())
            watch->added({L"fixture-interface-A",L"fixture-interface-A",true,true});
        if(watch->acceptingInitialAddition())
            watch->added({L"fixture-interface-B",L"合成输入",true,true});
        watch->enumerationCompleted();
        return watch->phase()==inv::Phase::ready;
    } catch(...) {return false;}
    inv::Phase phase() const noexcept override {return watch?watch->phase():inv::Phase::revoked;}
    std::vector<inv::Row> rows() const override {return watch?watch->rows():std::vector<inv::Row>{};}
    bool select(const inv::Row& row,void* hwnd,Id visit,Id cat,Id slot) noexcept override try {
        if(!watch || !foreground(hwnd)) return false;
        const auto key=watch->pin(row);
        if(!key) return false;
        trial.present(Trial::Visit{{1,2,3,visit,cat,slot,visit},visit,*key});
        return true;
    } catch(...) {return false;}
    void leave(bool drop) noexcept override {
        trial.present(std::nullopt);
        if(drop && watch) {watch->revoke();watch.reset();}
    }
    bool requestApp(void*) noexcept override try {
        const auto action=trial.beginAppRequest(true);
        return action && trial.submitAppRequest(*action,std::make_unique<Permission>(calls,
            [](void* scope) noexcept {
                const auto& self=*static_cast<FakeActions*>(scope);
                return self.pending() && !self.canTest();
            },this));
    } catch(...) {return false;}
    bool testSelected() noexcept override {
        return trial.testSelected(true,c::LocalReviewFixture::read,c::LocalReviewFixture::monitor,
            [this](const inv::SelectionKey& row,c::Context,const auto& final) noexcept -> std::unique_ptr<diag::detail::Attempt> {
                if(!final() || !row.live()) return {};
                ++calls.tests;
                return std::unique_ptr<Pending>(new(std::nothrow) Pending(calls));
            });
    }
    bool pending() const noexcept override {return trial.hasOutstanding();}
    bool canTest() const noexcept override {return trial.canTestSelected();}
    std::optional<diag::Result> poll() noexcept override {return trial.poll(c::LocalReviewFixture::recheck);}
    void changeTopology() {if(watch) watch->revoke();}
private:
    std::unique_ptr<inv::WatchEpoch> watch;
    Trial trial;
};

template<class T> T& child(app::Screen& panel,const char* id) {
    auto* p=dynamic_cast<T*>(panel.findChildWithID("captureDiag."+ju::String(id)));
    need(p!=nullptr,id);
    return *p;
}
void pump(int ms=35) {ju::MessageManager::getInstance()->runDispatchLoopUntil(ms);}
template<class Fn> void until(Fn condition,const char* why) {
    const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(4);
    while(!condition() && std::chrono::steady_clock::now()<end) pump();
    need(condition(),why);
}
void pointer(ju::Button& b,bool down) {
    const ju::Point<float> point{8,8};
    const auto time=ju::Time::getCurrentTime();
    ju::MouseEvent e(ju::Desktop::getInstance().getMainMouseSource(),point,
        ju::ModifierKeys(down?ju::ModifierKeys::leftButtonModifier:0),
        0,0,0,0,0,&b,&b,time,point,time,1,false);
    auto& target=static_cast<ju::Component&>(b);
    if(down) target.mouseDown(e);else target.mouseUp(e);
}
void press(ju::Button& b) {
    need(b.isShowing() && b.isEnabled(),"button not ready");
    pointer(b,true);pointer(b,false);pump();
}

void run() {
    auto backend=std::make_unique<FakeActions>();
    auto& observed=*backend;
    app::Screen panel(std::move(backend),true);
    ju::DocumentWindow window("Windows diagnostic engineering fixture",ju::Colours::black,0);
    window.setBounds(40,40,780,340);window.setContentNonOwned(&panel,false);window.setVisible(true);pump();
    auto& scan=child<ju::Button>(panel,"scan");
    auto& pick=child<ju::Button>(panel,"pick");
    auto& request=child<ju::Button>(panel,"request");
    auto& test=child<ju::Button>(panel,"test");
    auto& rows=child<ju::ComboBox>(panel,"rows");
    auto& warning=child<ju::Label>(panel,"warning");
    auto& status=child<ju::Label>(panel,"status");
    const auto success=[&]{return status.getText().contains(app::tr("引用已释放"));};
    need(warning.isShowing() && warning.getText().contains(app::tr("可能出现 Windows 系统弹窗")) &&
         warning.getText().contains(app::tr("不证明能录音")),"missing explicit prompt/no recording warning");
    scan.triggerClick();request.triggerClick();test.triggerClick();pump(170);
    need(!observed.calls.scans && !observed.calls.requests && !observed.calls.tests,"ambient native action path");

    auto bindSelected=[&] {
        until([&]{return scan.isEnabled();},"scan did not re-enable");
        press(scan);
        until([&]{return rows.getNumItems()==2 && rows.isEnabled();},"no current opaque catalogue");
        need(!rows.getSelectedId() && !request.isEnabled() &&
             !rows.getItemText(0).contains("fixture-interface"),"named opaque row or automatic choice");
        rows.setSelectedId(rows.getItemId(1),ju::sendNotificationSync);
        pump();
        need(!request.isEnabled(),"menu alone authorized request");
        press(pick);
        need(request.isEnabled() && !rows.isEnabled() && !test.isEnabled(),"selection skipped distinct permission");
    };
    auto appAttempt=[&] {
        observed.calls.appDone=false;
        observed.calls.guardedDuringStart=false;
        const auto count=observed.calls.requests;
        press(request);
        need(observed.calls.requests==count+1 && observed.pending() && !test.isEnabled(),
             "permission request failed or enabled premature test");
        need(observed.calls.guardedDuringStart,"reentrant permission start looked retired");
    };
    auto approved=[&] {
        observed.calls.appDone=true;
        until([&]{return test.isEnabled();},"eligible retained permission not reflected");
    };
    bindSelected();appAttempt();approved();
    test.triggerClick();pump(130);
    need(!observed.calls.tests,"programmatic program clicked the exact interface test");
    press(test);
    need(observed.calls.tests==1 && observed.pending() && !test.isEnabled() && !success(),
         "separate exact test was not held pending");
    observed.calls.exactDone=true;
    until(success,"completed exact retained result not reported");
    need(!observed.pending() && observed.calls.completed==1 &&
         status.getText().contains(app::tr("未验证设备或录音")),"technical result became a recordability claim");

    bindSelected();appAttempt();approved();
    observed.calls.exactDone=false;
    pointer(test,true);
    observed.changeTopology();
    pump(150);
    pointer(test,false);pump();
    need(observed.calls.tests==1 && !test.isEnabled() && !request.isEnabled() &&
         rows.getNumItems()==0 && !success(),"stale pointer survived watcher revocation");

    bindSelected();appAttempt();
    window.setVisible(false);
    pump(150);
    need(observed.pending() && !success() && !test.isEnabled(),
         "hidden route destroyed pending app access or showed a result");
    observed.calls.appDone=true;
    until([&]{return !observed.pending();},"hidden app request didn't retire on owner");
    window.setVisible(true);
    until([&]{return scan.isEnabled();},"shown screen not available for explicit new refresh");
    need(!request.isEnabled() && !test.isEnabled() && !success(),"return reused hidden app access");

    bindSelected();appAttempt();approved();
    press(test);
    need(observed.calls.tests==2 && observed.pending(),"second explicit diagnostic missing");
    unsigned closes{};
    panel.readyToClose=[&]{++closes;};
    panel.beginClose();
    pump(150);
    need(!closes && observed.pending() && !test.isEnabled() && !warning.getText().isEmpty() && !success(),
         "close guessed retirement or hid warning and retained owner too early");
    observed.calls.exactDone=true;
    until([&]{return closes==1;},"close did not resume after actual retained operation retired");
    need(!observed.pending() && observed.calls.completed==2 && !success(),
         "closing screen surfaced a stale result");
    window.clearContentComponent();
    std::puts("PASS Windows diagnostic mounted controls: explicit scan/select/permission/distinct test; no raw ID; in-call, hidden and closing retire without late success; injected no hardware");
}
}
int main() try {ju::ScopedJuceInitialiser_GUI gui;run();return 0;}
catch(const std::exception& e) {std::fprintf(stderr,"FAIL %s\n",e.what());return 1;}
