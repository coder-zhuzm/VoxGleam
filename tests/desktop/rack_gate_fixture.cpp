// Isolated JUCE fixture. Links gui_basics and audio_formats only. No audio
// device manager, user files, plug-in loading, native picker or Live Lab.
#include "apps/desktop/scene_workspace.hpp"
#include <cstdio>
#include <stdexcept>
#include <limits>

namespace {
namespace scene=voxgleam::rack::scene;
using Gate=voxgleam::rack::GateSettings;
using namespace juce;
void require(bool ok,const char* message) { if (!ok) throw std::runtime_error(message); }
template<class T> T* find(Component& from,const String& id={}) {
    if (auto* c=dynamic_cast<T*>(&from); c && (id.isEmpty() || c->getComponentID()==id)) return c;
    for (auto* child:from.getChildren()) if (auto* c=find<T>(*child,id)) return c;
    return nullptr;
}
template<class T> T& control(Component& from,const String& id={}) {
    auto* c=find<T>(from,id);
    require(c!=nullptr,"missing rack control");
    return *c;
}
class Window final : public juce::DocumentWindow {
public:
    Window() : DocumentWindow("VoxGleam gate fixture",juce::Colours::black,0) {}
    void closeButtonPressed() override {}
};
void editorTests() {
    scene::Editor owner;
    Gate proposed{true,-34.5f,22.f,1.5f,140.f,200.f};
    require(owner.replaceGate({},proposed).error==scene::Error::locked,"unknown transport accepted");
    owner.recording(scene::Activity::idle); owner.streaming(scene::Activity::idle);
    auto candidate=scene::factory()[1].scene;
    require(bool(owner.replace(candidate)) && bool(owner.saveAs(u8"baseline")),"seed");
    auto expected=owner.snapshot();
    expected.current.gate=proposed;
    require(bool(owner.replaceGate({},proposed)),"valid gate refused");
    require(!owner.replaceGate({},{}),"stale gate accepted");
    for (float invalid:{-1.f,601.f,std::numeric_limits<float>::quiet_NaN()}) {
        auto wrong=proposed; wrong.holdMs=invalid;
        require(!owner.replaceGate(proposed,wrong),"invalid hold accepted");
    }
    owner.streaming(scene::Activity::busy);
    require(!owner.replaceGate(proposed,{}),"active stream accepted");
    require(scene::archive::encode(owner.snapshot())==scene::archive::encode(expected),
            "rejected write or unrelated settings changed");
    std::puts("PASS stopped-only, freshness, invalid values, unrelated fields and named bank");
}
// Return only the response-chart pixels; text fields and buttons are excluded.
auto chart(Component& panel) {
    auto area=panel.getLocalBounds().reduced(10,5).withTrimmedTop(26);
    auto graph=area.removeFromLeft(area.getWidth()*2/5).reduced(2,4)
                   .withTrimmedLeft(38).reduced(0,16);
    auto image=panel.createComponentSnapshot(panel.getLocalBounds());
    require(image.isValid() && graph.getHeight()>40,"no chart render");
    std::vector<juce::uint32> pixels;
    for (int y=graph.getY();y<graph.getBottom();++y)
        for (int x=graph.getX();x<graph.getRight();++x)
            pixels.push_back(image.getPixelAt(x,y).getARGB());
    return pixels;
}
void runUi() {
    ::desktop::RackWithScenes host(scene::TransportBinding::noInAppTransportsInThisBuild);
    host.setSize(880,438);
    Window window;
    window.setContentNonOwned(&host,true);
    window.centreWithSize(880,438);
    window.setVisible(true);
    // Workbench adds this page hidden. Select it after the top-level peer exists.
    host.setVisible(false); host.setVisible(true);
    auto& rack=control<::desktop::RackPanel>(host);
    auto& gate=rack.gateDraft();
    auto& eq=rack.eqDraft();
    auto& pick=control<TextButton>(rack,"rackvoice.gate");
    auto& back=control<TextButton>(rack,"rackvoice.eq");
    auto& enable=control<ToggleButton>(gate,"rackgate.enable");
    auto& reset=control<TextButton>(gate,"rackgate.reset");
    auto& save=control<TextButton>(gate,"rackgate.save");
    auto& bank=host.sceneControls().sceneBank();
    require(host.getPeer() && eq.isShowing() && !gate.isShowing() && pick.isShowing(),"initial rack");
    require(pick.getHeight()>=20 && !pick.getBounds().intersects(back.getBounds()),"rack selector layout");
    pick.onClick();
    require(gate.isShowing() && !eq.isShowing() && save.isShowing() && !save.isEnabled(),"gate entry");
    require(enable.isEnabled(),"offline scene owner did not grant edit permission");
    const auto flat=chart(gate);
    enable.setToggleState(true,sendNotificationSync);
    const auto enabled=chart(gate);
    require(flat!=enabled,"gate toggle did not update the gain chart");
    auto slider=[&](const char* id)->Slider& {return control<Slider>(gate,String("rackgate.")+id);};
    for (const char* id:{"threshold","range","attack","hold","release"}) {
        auto& s=slider(id);
        require(s.isShowing() && s.isTextBoxEditable() && s.getWantsKeyboardFocus() &&
                gate.getLocalBounds().contains(s.getBounds()) && s.getWidth()>105,"numeric control layout");
    }
    slider("threshold").setValue(-34.5,sendNotificationSync);
    slider("range").setValue(0,sendNotificationSync);
    require(chart(gate)==flat,"zero range should be transparent");
    slider("range").setValue(22,sendNotificationSync);
    slider("attack").setValue(1.5,sendNotificationSync);
    slider("release").setValue(200,sendNotificationSync);
    auto& hold=slider("hold");
    hold.showTextBox();
    control<TextEditor>(hold).setText("140 ms",false);
    hold.hideTextBox(false);
    require(chart(gate)!=enabled && bank.snapshot().current.gate==Gate{} && save.isEnabled(),"auto-save");
    back.onClick();
    require(eq.isShowing() && !gate.isShowing(),"EQ return");
    pick.onClick();
    require(save.isEnabled() && hold.getValue()==140,"lost gate edits when inspecting EQ");
    reset.onClick();
    require(chart(gate)==flat && !save.isEnabled(),"reset");
    enable.setToggleState(true,sendNotificationSync);
    slider("threshold").setValue(-34.5,sendNotificationSync);
    slider("range").setValue(22,sendNotificationSync);
    slider("attack").setValue(1.5,sendNotificationSync);
    hold.setValue(140,sendNotificationSync);
    slider("release").setValue(200,sendNotificationSync);
    save.onClick();
    const Gate target{true,-34.5f,22.f,1.5f,140.f,200.f};
    require(bank.snapshot().current.gate==target && !save.isEnabled(),"explicit gate save");
    const auto copy=scene::archive::decode(scene::archive::encode(bank.snapshot()));
    require(copy.current.gate==target,"gate archive roundtrip");
    hold.setValue(350,sendNotificationSync);
    host.setVisible(false); host.setVisible(true);
    require(hold.getValue()==140 && !save.isEnabled(),"stale edits survived owner change");
    hold.setValue(240,sendNotificationSync);
    host.sceneControls().requireTransportOwners();
    save.onClick(); // force a stale button click before the next UI timer tick
    require(bank.snapshot().current.gate==target,"locked owner accepted stale click");
    host.setVisible(false); host.setVisible(true);
    require(!hold.isEnabled() && !save.isEnabled() && !enable.isEnabled(),"locked controls");
    require(!host.armEnabled() && host.state()==voxgleam::rack::PanelState::disconnected &&
            !host.selectedBackingPreview(),"audio route or backing changed");
    window.clearContentComponent();
    std::puts("PASS native JUCE rack window: selector, chart, numeric editor, bypass, EQ return, reset,"
              " save, archive roundtrip, re-entry, stale click, lock, no audio route");
}
template<class T,class Match> T* match(Component& c,const Match& pred) {
    if(auto* node=dynamic_cast<T*>(&c);node && pred(*node)) return node;
    for(auto* child:c.getChildren()) if(auto* node=match<T>(*child,pred)) return node;
    return nullptr;
}
void draftProtection() {
    ::desktop::RackWithScenes host(scene::TransportBinding::noInAppTransportsInThisBuild);
    host.setSize(880,438);
    Window window;
    window.setContentNonOwned(&host,true);
    window.centreWithSize(880,438);
    window.setVisible(true);
    host.setVisible(false); host.setVisible(true);
    auto& rack=control<::desktop::RackPanel>(host);
    require(host.mayLeaveDrafts() && host.mayLeaveDrafts(true) && !host.hasUncommittedEdits(),"clean initial state");
    control<TextButton>(rack,"rackvoice.gate").onClick();
    auto& gate=rack.gateDraft();
    auto& threshold=control<Slider>(gate,"rackgate.threshold");
    threshold.showTextBox();
    auto& label=control<Label>(threshold);
    require(label.getCurrentTextEditor() && host.mayLeaveDrafts(),"mere focus blocked leave");
    label.getCurrentTextEditor()->setText("-54.5",false);
    require(host.hasUncommittedEdits() && !host.mayLeaveDrafts() && !host.hasUnbackedSceneEdits(),
            "unsubmitted numeric edit was missed");
    threshold.hideTextBox(true);
    require(host.mayLeaveDrafts(true),"explicit discarded text still counted");
    threshold.setValue(-55.,sendNotificationSync);
    const auto ticket=host.requestReaderDrain();
    require(host.readersDrained(ticket) && !host.mayLeaveDrafts() && threshold.getValue()==-55.,
            "reader exit changed an uncommitted draft");
    control<TextButton>(gate,"rackgate.reset").onClick();
    require(host.mayLeaveDrafts(true),"explicit gate reset didn't clear draft");
    threshold.setValue(-56.,sendNotificationSync);
    control<TextButton>(gate,"rackgate.save").onClick();
    require(host.mayLeaveDrafts() && !host.mayLeaveDrafts(true) && host.hasUnbackedSceneEdits(),
            "gate apply confused local draft and session backup");

    control<TextButton>(rack,"rackvoice.sends").onClick();
    auto& sends=rack.sendsDraft();
    auto& delay=control<Slider>(sends,"racksends.delay");
    delay.setValue(45.,sendNotificationSync);
    require(!host.mayLeaveDrafts(),"unapplied send not protected");
    control<TextButton>(sends,"racksends.reset").onClick();
    require(host.mayLeaveDrafts(),"send reset did not clear guard");

    control<TextButton>(rack,"rackvoice.eq").onClick();
    auto& eq=rack.eqDraft();
    auto* gain=match<Slider>(eq,[](auto& x){return x.getTitle()==String::fromUTF8("增益");});
    auto command=[&](const char* name) {
        auto* b=match<TextButton>(eq,[&](const auto& x){return x.getButtonText()==String::fromUTF8(name);});
        require(b && b->isEnabled(),"EQ action missing");
        b->onClick();
    };
    require(gain && gain->isEnabled(),"EQ gain is not editable");
    gain->setValue(4.,sendNotificationSync);
    require(!host.mayLeaveDrafts(),"unapplied EQ not detected");
    command("旁通四段");
    require(gain->getValue()==0. && !host.mayLeaveDrafts(),"flat preview concealed an unapplied EQ edit");
    command("撤回旁通");
    command("还原");
    require(host.mayLeaveDrafts(),"explicit EQ reset didn't clear guard");
    gain->setValue(5.,sendNotificationSync);
    command("保存草稿");
    require(host.mayLeaveDrafts(),"explicit EQ apply left a draft");
    command("旁通四段");
    command("保存草稿");
    require(host.mayLeaveDrafts(),"explicitly saved flat EQ counted its undo as uncommitted");

    auto* sceneButton=match<TextButton>(host,[](const auto& x){return x.getButtonText()==String::fromUTF8("场景配置");});
    require(sceneButton && sceneButton->isEnabled(),"no scene view");
    sceneButton->onClick();
    auto& selected=control<ComboBox>(host,"rackscene.scene");
    selected.setSelectedId(2,sendNotificationSync);
    require(host.mayLeaveDrafts(),"scene selection falsely counts as draft");
    auto& name=control<TextEditor>(host,"rackscene.name");
    name.setText("In progress",true);
    require(!host.mayLeaveDrafts() && host.hasUncommittedEdits(),"scene name work not detected");
    name.setText({},true);
    require(host.mayLeaveDrafts() && !host.mayLeaveDrafts(true),"scene input clear discarded backup requirement");
    window.clearContentComponent();
    std::puts("PASS Classic draft guard: Gate, Sends, EQ, unsubmitted editor, stashed bypass, selection, explicit reset/apply and reader exit separation");
}
}
int main() try {
    ScopedJuceInitialiser_GUI gui;
    editorTests();
    runUi();
    draftProtection();
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr,"FAIL %s\n",e.what()); return 1;
}
