// The actual scene workspace and edit routes, without audio devices, files or plug-ins.
#include "apps/desktop/scene_workspace.hpp"
#include <iostream>
#include <stdexcept>
namespace {
using namespace juce;
using Workspace=desktop::SceneWorkspace;
namespace rs=desktop::rackScene;
String t(const char* raw){return String::fromUTF8(raw);}
void require(bool ok,const char* why){if(!ok) throw std::runtime_error(why);}
template<class C,class Pred> C* find(Component& root,const Pred& pred) {
    if(auto* c=dynamic_cast<C*>(&root);c && pred(*c)) return c;
    for(auto* child:root.getChildren()) if(auto* c=find<C>(*child,pred)) return c;
    return nullptr;
}
template<class C> C& control(Component& root,const char* id) {
    auto* c=find<C>(root,[&](const C& item){return item.getComponentID()==id;});
    require(c!=nullptr,"scene control missing"); return *c;
}
void run() {
    Workspace ws(rs::TransportBinding::noInAppTransportsInThisBuild);
    DocumentWindow window("Scene working title",Colours::black,0);
    window.setContentNonOwned(&ws,false); window.setBounds(50,50,820,450); window.setVisible(true);
    ws.setFront(true);
    auto& pick=control<ComboBox>(ws,"rackscene.scene");
    auto& recall=control<Button>(ws,"rackscene.recall");
    pick.setSelectedId(2,sendNotificationSync);
    recall.onClick();
    control<TextEditor>(ws,"rackscene.name").setText("Original",false);
    control<Button>(ws,"rackscene.save").onClick();
    require(pick.getSelectedId()==5 && ws.sceneBank().snapshot().users.size()==1,"failed to create named scene");
    const auto named=ws.sceneBank().snapshot().users[0];
    auto* current=find<Label>(ws,[](const Label& l){return l.getText().endsWith("  ·  0/4");});
    require(current!=nullptr,"working title missing");
    const auto hasNamed=[&]{return current->getText()=="Original  ·  0/4";};
    const auto hasWorking=[&]{return current->getText()==t("工作配置  ·  0/4");};
    const auto unchangedLibrary=[&]{const auto& bank=ws.sceneBank().snapshot().users;
        return bank.size()==1 && bank[0].name==named.name && rs::sameConfiguration(bank[0].scene,named.scene);};
    const auto recallOriginal=[&]{
        require(pick.getSelectedId()==5,"working edit changed the selected scene");
        recall.onClick();
        require(hasNamed() && rs::sameConfiguration(ws.sceneBank().snapshot().current,named.scene),"explicit recall did not restore original");
    };
    const auto exercise=[&](auto read,auto alter,auto save,const char* reason){
        recallOriginal();
        const auto shown=read();
        auto changed=shown; alter(changed);
        require(!save(shown,changed) && hasNamed(),"rack accepted edit while scenes page front");
        ws.setFront(false);
        require(save(shown,shown),"no-op rejected");
        require(!save(changed,shown),"stale shown value accepted");
        ws.setFront(true);
        require(hasNamed() && unchangedLibrary(),"rejected/no-op edit cleared scene provenance");
        ws.setFront(false);
        require(save(shown,changed),"valid working edit rejected");
        ws.setFront(true);
        require(hasWorking(),reason);
        require(pick.getSelectedId()==5 && unchangedLibrary() && read()==changed,"saved scene/selection altered or work not applied");
    };
    exercise([&]{return ws.peakEq();},[](auto& v){v[0].db+=2.;},
             [&](const auto& a,const auto& b){return ws.saveRackEq(a,b);},"working title stale after EQ save");
    exercise([&]{return ws.sceneBank().snapshot().current.gate;},[](auto& v){v.enabled=!v.enabled;},
             [&](const auto& a,const auto& b){return ws.saveRackGate(a,b);},"working title stale after gate save");
    exercise([&]{const auto& v=ws.sceneBank().snapshot().current;return desktop::RackSendsPanel::Draft{v.sendSettings,v.sends};},
             [](auto& v){v.amounts.enabled=!v.amounts.enabled;},
             [&](const auto& a,const auto& b){return ws.saveRackSends(a,b);},"working title stale after sends save");
    recallOriginal();
    auto& name=control<TextEditor>(ws,"rackscene.name");
    auto& saveCopy=control<Button>(ws,"rackscene.save");
    auto& erase=control<Button>(ws,"rackscene.erase");
    const auto addCopy=[&](const String& label){
        name.setText(label,false);
        saveCopy.onClick();
    };
    // Clear only the recalled user identity, never another copy or the
    // identically labelled built-in provenance.
    addCopy("Unrelated");
    require(pick.getSelectedId()==6 && erase.isEnabled(),"unrelated row wasn't selected");
    erase.onClick();
    require(hasNamed(),"delete unrelated row cleared recalled title");
    require(pick.getSelectedId()==1 && !erase.isEnabled() && unchangedLibrary() &&
            rs::sameConfiguration(ws.sceneBank().snapshot().current,named.scene),
            "deletion left a stale selection or altered recalled content");
    pick.setSelectedId(2,sendNotificationSync); recall.onClick();
    const auto factoryLabel=t("流行唱歌 · 内建");
    const auto factoryCurrent=ws.sceneBank().snapshot().current;
    require(current->getText()==factoryLabel+"  ·  0/4","built-in recall label missing");
    addCopy(factoryLabel);
    require(pick.getSelectedId()==6 && erase.isEnabled(),"matching user label wasn't selected");
    erase.onClick();
    require(current->getText()==factoryLabel+"  ·  0/4" && unchangedLibrary() &&
            rs::sameConfiguration(ws.sceneBank().snapshot().current,factoryCurrent),
            "deleting a same-label user copy cleared built-in recall");
    pick.setSelectedId(5,sendNotificationSync); recallOriginal();
    const auto beforeDenied=ws.sceneBank().snapshot();
    ws.requireTransportOwners();
    require(!erase.isEnabled(),"delete enabled with unknown owner activity");
    erase.onClick(); // deliberately exercise stale delivered intent
    require(hasNamed() && pick.getSelectedId()==5 &&
            rs::sameSnapshot(ws.sceneBank().snapshot(),beforeDenied),
            "rejected deletion changed the recalled scene or bank");
    ws.acceptTransport(rs::TransportOwner::recording,{1,rs::TransportPhase::stoppedAndDrained});
    ws.acceptTransport(rs::TransportOwner::streaming,{1,rs::TransportPhase::stoppedAndDrained});
    require(erase.isEnabled(),"delete didn't recover after both owners drained");
    erase.onClick();
    require(hasWorking() && pick.getSelectedId()==1 && !erase.isEnabled() &&
            ws.sceneBank().snapshot().users.empty() &&
            rs::sameConfiguration(ws.sceneBank().snapshot().current,named.scene),
            "deleting the recalled scene did not preserve working audio configuration");
    std::puts("PASS: deletion preserves unrelated and same-label built-in recall; denied deletion changes nothing; active user deletion preserves settings and clears deleted selection.");
    auto& status=control<Label>(ws,"rackscene.status");
    const auto message=t("场景名过长，最多 128 个 UTF-8 字节");
    const auto putDraft=[&](const String& input){
        name.setText({},false);
        // Same insertion path as JUCE paste without using the system clipboard.
        name.insertTextAtCaret(input);
        // Deliver the normal text-change callback synchronously in this fixture.
        name.onTextChange();
    };
    String chinese;
    for(int i=0;i<42;++i) chinese+=t("声");
    const auto maxAllowed=chinese+"AB", overLimit=maxAllowed+"C";
    require(maxAllowed.getNumBytesAsUTF8()==128 && overLimit.getNumBytesAsUTF8()==129,"incorrect UTF-8 fixture");
    putDraft(overLimit);
    require(name.getText()==overLimit && !saveCopy.isEnabled() && status.getText()==message,
            "129-byte Chinese draft lacks an actionable feedback message");
    name.onReturnKey();
    require(ws.sceneBank().snapshot().users.empty() && name.getText()==overLimit,
            "Enter stored or truncated the over-limit draft");
    ws.acceptTransport(rs::TransportOwner::recording,{2,rs::TransportPhase::active});
    require(name.getText()==overLimit && !saveCopy.isEnabled() && status.getText().contains(t("已锁定")),
            "transport lock lost the draft or warning");
    ws.acceptTransport(rs::TransportOwner::recording,{3,rs::TransportPhase::stoppedAndDrained});
    require(name.getText()==overLimit && !saveCopy.isEnabled() && status.getText()==message,
            "unlock did not restore the unsaved name and its warning");
    const auto ascii=String::repeatedString("X",129);
    putDraft(ascii);
    require(name.getText()==ascii && !saveCopy.isEnabled() && status.getText()==message,
            "129-character ASCII paste was silently truncated");
    putDraft(overLimit);
    name.setHighlightedRegion({maxAllowed.length(),overLimit.length()});
    name.insertTextAtCaret({});
    name.onTextChange();
    require(name.getText()==maxAllowed && saveCopy.isEnabled() && status.getText()!=message,
            "shortening to 128 did not immediately restore save");
    name.onReturnKey();
    const auto& savedUsers=ws.sceneBank().snapshot().users;
    const std::u8string expectedName(reinterpret_cast<const char8_t*>(maxAllowed.toRawUTF8()));
    require(savedUsers.size()==1 && savedUsers[0].name==expectedName && pick.getSelectedId()==5 &&
            name.getText().isEmpty() && rs::sameConfiguration(savedUsers[0].scene,named.scene),
            "valid shortened name was not saved byte-for-byte");
    std::puts("PASS: intact 129-byte Chinese/ASCII paste, UTF-8 limit feedback, draft retained on lock/unlock, exact 128-byte save.");
    window.clearContentComponent();
    std::puts("PASS: named scene -> EQ/gate/sends -> working title; rejected, stale and no-op preserve original; selected row, library and re-recall intact.");
}
}
int main() try { juce::ScopedJuceInitialiser_GUI gui; run(); return 0; }
catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<std::endl;return 1;}
