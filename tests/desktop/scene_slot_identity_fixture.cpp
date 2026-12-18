// Real SceneRackPanel buttons with synthetic identities only. No host or scanner.
#include "apps/desktop/scene_rack_panel.hpp"
#include <iostream>

namespace {
using namespace juce;
namespace rs=desktop::rackScene;
String t(const char* s) { return String::fromUTF8(s); }
void check(bool ok,const char* why) { if (!ok) throw std::runtime_error(why); }
template<class F> void waitFor(F ready,const char* why) {
    const auto until=Time::getMillisecondCounterHiRes()+4500.;
    while(!ready() && Time::getMillisecondCounterHiRes()<until)
        MessageManager::getInstance()->runDispatchLoopUntil(10);
    check(ready(),why);
}
Component* descend(Component& parent,const String& id) {
    if(parent.getComponentID()==id) return &parent;
    for(auto* child:parent.getChildren())
        if(auto* match=descend(*child,id)) return match;
    return nullptr;
}
rs::PluginKey key(std::uint8_t uid,std::uint8_t hash) {
    rs::PluginKey identity;
    identity.uid.fill(uid); identity.sha256.fill(hash);
    return identity;
}
void test() {
    rs::Editor editor;
    editor.recording(rs::Activity::idle); editor.streaming(rs::Activity::idle);
    const auto a=key(0xa1,0xb2), b=key(0xc3,0xd4), c=key(0xe5,0xf6);
    rs::Scene scene;
    scene.slots[0]=rs::Insert{a,false,{3,4,5}};
    scene.slots[1]=rs::Insert{b,true,{7}};
    scene.slots[2]=rs::Insert{c,false,{8}};
    const std::array<rs::Candidate,3> approved{{{a,true},{b,true},{c,true}}};
    check(static_cast<bool>(editor.replace(scene,approved)),"could not set synthetic scene");
    check(static_cast<bool>(editor.saveAs(u8"Original")),"could not set library control");
    const auto baseline=editor.snapshot();
    desktop::SceneRackPanel panel(editor);
    DocumentWindow window("VoxGleam synthetic slot identity",Colours::black,0);
    window.setContentNonOwned(&panel,false); window.setBounds(50,50,535,375); window.setVisible(true);
    panel.setInventory({{{key(0xa1,0xa2),true},"Same UID, other version"},{{b,false},"Blocked"},
                        {{c,true},"Duplicated 1"},{{c,true},"Duplicated 2"}});
    const auto detail=[&](int index) {
        return dynamic_cast<TextButton*>(descend(panel,"rackscene."+String(index)+".identity"));
    };
    const auto box=[&] { return dynamic_cast<CallOutBox*>(descend(panel,"rackscene.slot-identity")); };
    const auto exercise=[&](int index,const String& why,const String& uid,const String& digest) {
        auto* button=detail(index);
        check(button && button->isShowing() && button->isEnabled(),"occupied slot has no details control");
        auto* name=descend(panel,"rackscene."+String(index)+".name");
        check(name && !name->getBounds().intersects(button->getBounds()),"details overlap slot name");
        button->triggerClick();
        waitFor([&]{return box()!=nullptr;},"click did not open identity popup");
        auto* reason=dynamic_cast<Label*>(descend(*box(),"rackscene.slot-identity-reason"));
        auto* value=dynamic_cast<TextEditor*>(descend(*box(),"rackscene.slot-identity-value"));
        check(reason && reason->getText()==t("槽 ")+String(index)+t(" · ")+why,
              "incorrect current-session reason");
        check(value && value->isReadOnly() &&
              value->getText()=="UID: "+String::repeatedString(uid,16)+"\nSHA-256: "+String::repeatedString(digest,32),
              "wrong exact identity, substituted build, or editable text");
        check(value->getText().length()==111,"identity fields not displayed in full");
        check(!descend(*box(),"rackscene.approve"),"details must not grant approval");
        check(rs::sameSnapshot(editor.snapshot(),baseline),"read-only view mutated scene or library");
    };
    check(detail(4) && !detail(4)->isVisible(),"empty slot exposes identity");
    exercise(1,t("精确版本未核验"),"a1","b2");
    box()->dismiss();
    waitFor([&]{return !box();},"first popup did not close");
    exercise(2,t("未批准用于配置"),"c3","d4");
    box()->dismiss();
    waitFor([&]{return !box();},"second popup did not close");
    exercise(3,t("插件身份冲突"),"e5","f6");
    editor.recording(rs::Activity::busy); panel.syncActivity();
    waitFor([&]{return !box();},"record lock left popup open");
    check(!detail(3)->isEnabled(),"record lock allows details popup");
    editor.recording(rs::Activity::idle); panel.syncActivity();
    exercise(1,t("精确版本未核验"),"a1","b2");
    panel.setInventory({{{a,true},"Exact"}});
    waitFor([&]{return !box();},"catalog replacement left stale result");
    exercise(1,t("精确身份已核验 · 未加载"),"a1","b2");
    box()->dismiss();
    waitFor([&]{return !box();},"last popup did not close");
    check(rs::sameSnapshot(editor.snapshot(),baseline),"identity view altered stored data");
    window.clearContentComponent();
    std::puts("PASS SceneRackPanel identity: real button/modal, absent exact build, blocked and duplicate reason, full non-editable UID/hash, locks, refreshed catalog, no mutation");
}
}
int main() try {
    ScopedJuceInitialiser_GUI gui;
    test();
    return 0;
} catch(const std::exception& e) { std::cerr<<"FAIL "<<e.what()<<std::endl; return 1; }
