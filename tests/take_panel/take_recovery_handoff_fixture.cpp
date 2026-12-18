// Actual recording/output panel, controlled chooser and clipboard stubs.
// Does not create a folder, read a take, run Python, or link audio devices.
#include "apps/desktop/take_output_panel.hpp"
#include <iostream>

namespace {
using namespace juce;
using desktop::OutputNotice;
using desktop::TakeOutputPanel;
using desktop::TakePanelSnapshot;

struct Port final : desktop::TakeOutputPort {
    TakePanelSnapshot state{};
    unsigned writes{};
    TakePanelSnapshot snapshot() const override {return state;}
    void selectFolder() override {++writes;}
    void record(desktop::takeRecording::Tracks,voxgleam::rack::Id) override {++writes;}
    void stopRecording() override {++writes;}
    void updateBuses(desktop::takeRouting::DualControls) override {++writes;}
};
String tr(const char* value) {return String::fromUTF8(value);}
void check(bool ok,const char* why) {if(!ok) throw std::runtime_error(why);}
template<class P> void waitFor(P p,const char* why) {
    const auto until=Time::getMillisecondCounterHiRes()+3500.;
    while(!p() && Time::getMillisecondCounterHiRes()<until)
        MessageManager::getInstance()->runDispatchLoopUntil(10);
    check(p(),why);
}
Component* below(Component& base,const String& id) {
    if(base.getComponentID()==id) return &base;
    for(auto* child:base.getChildren()) if(auto* hit=below(*child,id)) return hit;
    return nullptr;
}
void test() {
    Port owner;
    owner.state.route=desktop::TakeRouteEvidence{};
    owner.state.checkpointAvailable=true;
    unsigned picks=0,copies=0;
    String copied;
    std::function<void(File)> reply;
    TakeOutputPanel panel(owner,{[&](std::function<void(File)> completion) {
        ++picks; reply=std::move(completion);
    },[&](const String& value) {
        ++copies; copied=value;
    }});
    DocumentWindow window("VoxGleam recovery handoff fixture",Colours::black,0);
    window.setContentNonOwned(&panel,false); window.setBounds(50,50,715,460); window.setVisible(true);
    const auto button=[&](const char* id){return dynamic_cast<TextButton*>(below(panel,id));};
    const auto pop=[&]{return dynamic_cast<CallOutBox*>(below(panel,"take.recovery-popup"));};
    const auto start=[&] {
        check(!reply,"previous test picker was not retired");
        auto* b=button("take.recovery");
        check(b && b->isShowing() && b->isEnabled(),"no recovery entry when offline");
        b->triggerClick();
        waitFor([&]{return bool(reply);},"recovery control did not request explicit path");
        return std::exchange(reply,{});
    };
    const auto close=[&] {
        check(pop()!=nullptr,"missing popup");
        pop()->dismiss();
        waitFor([&]{return !pop();},"recovery popup did not close");
    };
    auto* record=button("take.record");
    auto* checkpoint=button("take.checkpoint");
    auto* recovery=button("take.recovery");
    check(record && !record->isEnabled() && checkpoint && !checkpoint->isEnabled() &&
          recovery && recovery->isEnabled() && !checkpoint->getBounds().intersects(recovery->getBounds()),
          "recovery either overlaps checkpoint or requires a recording route");
    const auto root=File::getCurrentWorkingDirectory().getChildFile("Synthetic never opened " + Uuid().toString());
    const auto stage=root.getChildFile(".voxgleam-take-14-6");
    start()(root.getChildFile(".voxgleam-take-014-6"));
    check(pop() && !button("take.recovery-copy-path"),"malformed name was accepted");
    close();
    start()(stage);
    auto* title=dynamic_cast<Label*>(below(panel,"take.recovery-status"));
    auto* body=dynamic_cast<TextEditor*>(below(panel,"take.recovery-guide"));
    auto* path=dynamic_cast<TextEditor*>(below(panel,"take.recovery-path"));
    check(title && title->getText().contains(tr("尚未校验")),"claims validation from name alone");
    check(body && body->isReadOnly() && body->getText().contains("scripts/recording/recover_take.py guided") &&
          body->getText().contains(tr("先只读校验")) && body->getText().contains("RECOVERED-PARTIAL.json") &&
          !body->getText().contains(stage.getFullPathName()),"unsafe or incomplete command handoff");
    check(path && path->isReadOnly() && path->getText()==stage.getFullPathName() && !copies,
          "path was changed or copied without a click");
    auto* copy=button("take.recovery-copy-path");
    check(copy!=nullptr,"no explicit path copy control");
    copy->triggerClick();
    waitFor([&]{return copies==1;},"explicit copy did not happen");
    check(copied==stage.getFullPathName() && !owner.writes,"changed path or invoked a transport action");
    close();
    start()(File{});
    check(!pop() && copies==1,"cancel displayed or disclosed a path");
    const auto stale=start();
    owner.state.notice=OutputNotice::writing; panel.refresh();
    check(!button("take.recovery")->isEnabled(),"writer busy allowed recovery handoff");
    owner.state.notice=OutputNotice::unavailable; panel.refresh();
    stale(stage);
    check(!pop() && copies==1,"late chooser reply escaped a busy transition");
    start()(stage);
    panel.setVisible(false);
    waitFor([&]{return !pop();},"leaving the panel retained path popup");
    check(picks==5 && owner.writes==0 && copies==1,"unexpected choices or transport changes");
    window.clearContentComponent();
    std::puts("PASS D6 panel: offline recovery entry, explicit synthetic choice, name only/unverified, static guided command, deliberate path copy, cancel, busy and navigation invalidation, no recorder actions");
}
}
int main() try {
    ScopedJuceInitialiser_GUI gui;
    test();
    return 0;
} catch(const std::exception& e) {
    std::cerr<<"FAIL "<<e.what()<<std::endl; return 1;
}
