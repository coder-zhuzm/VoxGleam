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
    window.clearContentComponent();
    std::puts("PASS: named scene -> EQ/gate/sends -> working title; rejected, stale and no-op preserve original; selected row, library and re-recall intact.");
}
}
int main() try { juce::ScopedJuceInitialiser_GUI gui; run(); return 0; }
catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<std::endl;return 1;}
