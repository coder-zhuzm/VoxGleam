// Standalone synthetic checks and JUCE control routing. No audio device,
// native file chooser, file/plug-in access or production window launch.
#include "apps/desktop/scene_workspace.hpp"
#include <cstdio>
#include <limits>
#include <stdexcept>
#include <vector>

namespace {
namespace rack=voxgleam::rack;
namespace scene=rack::scene;
using namespace juce;
using Draft=rack::SendDraft;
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
class Window final : public DocumentWindow {
public:
    Window() : DocumentWindow("VoxGleam sends fixture",Colours::black,0) {}
    void closeButtonPressed() override {}
};
constexpr Draft target{{225,.5f,.6f},{true,.8f,.6f}};
Draft value(const scene::Scene& s) { return {s.sendSettings,s.sends}; }

void impulses() {
    auto dsp=std::make_unique<rack::Sends>();
    const auto measure=[&](const Draft& d){return rack::previewSends(*dsp,d).peaks;};
    const auto quiet=[](const auto& p) {
        return std::none_of(p.begin(),p.end(),[](const auto& e){return e.delay || e.room;});
    };
    const auto close=[](float a,float b){return std::abs(a-b)<.00001f;};
    require(quiet(measure({})),"default should be silent");
    const auto wet=measure(target);
    require(std::none_of(wet.begin(),wet.begin()+45,[](const auto& p){return p.delay!=0;}) &&
            close(wet[45].delay,.4f) && close(wet[90].delay,.4f*.65f*.5f),
            "225/450 ms echo timing and feedback");
    require(close(wet[4].room,.21f*.6f) && close(wet[6].room,.21f*.6f) &&
            close(wet[7].room,.18f*.6f) && close(wet[8].room,.18f*.6f),"four synthetic room reflections");
    auto muted=target; muted.amounts.enabled=false;
    require(quiet(measure(muted)),"disabled preview not quiet");
    auto solo=target; solo.amounts.room=0;
    const auto delayOnly=measure(solo);
    require(close(delayOnly[45].delay,.4f) &&
            std::none_of(delayOnly.begin(),delayOnly.end(),[](const auto& p){return p.room!=0;}),
            "wet lanes not independent or stale tail");
    auto invalid=target; invalid.settings.delayMs=751;
    require(quiet(measure(invalid)),"invalid synthetic geometry");
    std::puts("PASS 48 kHz actual Sends impulse: direct and feedback timing, room taps, dry excluded, mute, no stale tail");
}
void editor() {
    scene::Editor e;
    require(!e.replaceSends({},target),"unknown transport");
    e.recording(scene::Activity::idle); e.streaming(scene::Activity::idle);
    auto initial=scene::factory()[0].scene;
    scene::Candidate c{{{1},{2}},true};
    initial.slots[0]=scene::Insert{c.key,false,{7,9}};
    require(bool(e.replace(initial,{&c,1})) && bool(e.saveAs(u8"old")),"seed scene");
    auto exact=e.snapshot();
    exact.current.sendSettings=target.settings;
    exact.current.sends=target.amounts;
    require(bool(e.replaceSends({},target)) && !e.replaceSends({},{}),"commit or stale check");
    auto invalid=target; invalid.settings.delayFeedback=.66f;
    require(!e.replaceSends(target,invalid),"invalid feedback accepted");
    invalid=target; invalid.amounts.room=std::numeric_limits<float>::quiet_NaN();
    require(!e.replaceSends(target,invalid),"NaN accepted");
    e.recording(scene::Activity::busy);
    require(!e.replaceSends(target,{}),"busy accepted");
    const auto bytes=scene::archive::encode(e.snapshot());
    require(bytes==scene::archive::encode(exact) && value(scene::archive::decode(bytes).current)==target,
            "plug-in slots, bank, unrelated parameters, or v1 archive");
    std::puts("PASS stopped-only narrow write, stale and invalid reject, v1 roundtrip preserves other fields");
}

auto chart(Component& panel) {
    auto area=panel.getLocalBounds().reduced(10,5).withTrimmedTop(26);
    auto graph=area.removeFromLeft(area.getWidth()*2/5).reduced(2,4)
                   .withTrimmedLeft(61).reduced(0,15);
    auto image=panel.createComponentSnapshot(panel.getLocalBounds());
    require(image.isValid() && graph.getHeight()>42,"missing JUCE chart");
    std::vector<juce::uint32> pixels;
    for (int y=graph.getY();y<graph.getBottom();++y)
        for (int x=graph.getX();x<graph.getRight();++x)
            pixels.push_back(image.getPixelAt(x,y).getARGB());
    return pixels;
}
void nativeUi() {
    namespace dt=::desktop;
    Window window;
    dt::RackWithScenes host(scene::TransportBinding::noInAppTransportsInThisBuild);
    host.setSize(880,350); // compact host with a platform-specific header.
    window.setContentNonOwned(&host,true);
    window.centreWithSize(880,350);
    window.setVisible(true);
    host.setVisible(false); host.setVisible(true);
    auto& rackPanel=control<dt::RackPanel>(host);
    auto& send=rackPanel.sendsDraft();
    auto& pick=control<TextButton>(rackPanel,"rackvoice.sends");
    auto& gate=control<TextButton>(rackPanel,"rackvoice.gate");
    auto& eq=control<TextButton>(rackPanel,"rackvoice.eq");
    auto& enable=control<ToggleButton>(send,"racksends.enable");
    auto& reset=control<TextButton>(send,"racksends.reset");
    auto& save=control<TextButton>(send,"racksends.save");
    auto& bank=host.sceneControls().sceneBank();
    require(host.getPeer() && rackPanel.eqDraft().isShowing() && pick.isShowing() && pick.getHeight()>=20,
            "default layout");
    pick.onClick();
    require(send.isShowing() && !rackPanel.eqDraft().isShowing() && enable.isEnabled() && !save.isEnabled(),
            "sends entry");
    const auto dry=chart(send);
    auto slider=[&](const char* id)->Slider& {return control<Slider>(send,String("racksends.")+id);};
    for (const char* id:{"delay","room","delayMs","delayFeedback","roomFeedback"}) {
        auto& s=slider(id);
        require(s.isShowing() && s.isTextBoxEditable() && s.getWantsKeyboardFocus() &&
                send.getLocalBounds().contains(s.getBounds()) && s.getWidth()>95,"compact control layout");
    }
    slider("delay").setValue(80,sendNotificationSync);
    require(chart(send)==dry,"disabled values should not activate preview");
    enable.setToggleState(true,sendNotificationSync);
    const auto echo=chart(send);
    require(echo!=dry,"echo chart missing");
    slider("room").setValue(60,sendNotificationSync);
    slider("delayFeedback").setValue(50,sendNotificationSync);
    slider("roomFeedback").setValue(60,sendNotificationSync);
    auto& ms=slider("delayMs");
    ms.showTextBox();
    control<TextEditor>(ms).setText("225 ms",false);
    ms.hideTextBox(false);
    require(ms.getValue()==225 && chart(send)!=echo && value(bank.snapshot().current)==Draft{} && save.isEnabled(),
            "text field, independent traces and explicit save only");
    gate.onClick();
    require(!send.isShowing() && rackPanel.gateDraft().isShowing(),"gate switch");
    eq.onClick();
    require(!rackPanel.gateDraft().isShowing() && rackPanel.eqDraft().isShowing(),"EQ switch");
    pick.onClick();
    require(ms.getValue()==225 && save.isEnabled(),"section switch lost draft");
    reset.onClick();
    require(chart(send)==dry && !save.isEnabled(),"reset draft");
    enable.setToggleState(true,sendNotificationSync);
    slider("delay").setValue(80,sendNotificationSync);
    slider("room").setValue(60,sendNotificationSync);
    slider("delayFeedback").setValue(50,sendNotificationSync);
    slider("roomFeedback").setValue(60,sendNotificationSync);
    ms.setValue(225,sendNotificationSync);
    save.onClick();
    require(value(bank.snapshot().current)==target && !save.isEnabled(),"commit");
    ms.setValue(550,sendNotificationSync);
    host.setVisible(false); host.setVisible(true);
    require(ms.getValue()==225 && !save.isEnabled(),"leave did not discard unsaved draft");
    ms.setValue(333,sendNotificationSync);
    host.sceneControls().requireTransportOwners();
    save.onClick(); // forced stale UI just before the usual timer refresh.
    require(value(bank.snapshot().current)==target,"stale click escaped lock");
    host.setVisible(false); host.setVisible(true);
    require(!ms.isEnabled() && !save.isEnabled() && !enable.isEnabled() &&
            !host.armEnabled() && host.state()==rack::PanelState::disconnected,"device guard");
    window.clearContentComponent();
    std::puts("PASS JUCE sends: compact layout, typed ms, chart/mute, gate/EQ switch, restore, save, leave/lock, no device route");
}
}
int main() try {
    impulses(); editor();
    ScopedJuceInitialiser_GUI gui;
    nativeUi();
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr,"FAIL %s\n",e.what());
    return 1;
}
