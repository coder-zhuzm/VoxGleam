// JUCE controls and render only. This fixture has no device, timer I/O or
// third-party plugin path. Programmatic notifications are not mouse testing.
#include "apps/desktop/four_band_eq_panel.hpp"
#include "core/rack/scene.hpp"
#include <cstdio>
#include <stdexcept>

namespace {
using namespace juce;
namespace scene=voxgleam::rack::scene;
namespace eq=voxgleam::rack::four_eq;
void require(bool b,const char* what){ if (!b) throw std::runtime_error(what);}
template<class T,class Match>
T* child(Component& root,Match matches) {
    for (auto* c:root.getChildren()) {
        if (auto* candidate=dynamic_cast<T*>(c); candidate && matches(*candidate)) return candidate;
        if (auto* candidate=child<T>(*c,matches)) return candidate;
    }
    return nullptr;
}
}
int main(int argc,char** argv) try {
    ScopedJuceInitialiser_GUI gui;
    desktop::FourBandEqPanel panel;
    panel.setBounds(0,0,895,168);
    scene::Editor owner;
    owner.recording(scene::Activity::idle); owner.streaming(scene::Activity::idle);
    const auto state=[&]{const auto& s=owner.snapshot().current;return eq::join(s.effects.eq,s.extraEq);};
    panel.onSaveDraft=[&](const auto& shown,const auto& draft){return bool(owner.replacePeakEq(shown,draft));};
    panel.follow(state(),true);
    auto* f=child<Slider>(panel,[](const auto& c){return c.getTitle()==String::fromUTF8("频率");});
    auto* g=child<Slider>(panel,[](const auto& c){return c.getTitle()==String::fromUTF8("增益");});
    auto* q=child<Slider>(panel,[](const auto& c){return c.getTitle()==String::fromUTF8("Q 值");});
    require(f && g && q && f->getWantsKeyboardFocus() && g->getWantsKeyboardFocus() &&
            q->getWantsKeyboardFocus() && f->isTextBoxEditable() && q->isTextBoxEditable(),
            "native exact fields must be focusable and editable");
    constexpr eq::Bands proposed{{{125,.75,1.6},{540,1.15,-2.2},{2800,1.55,2.8},{9100,2.25,-1.9}}};
    for (unsigned i=0;i<4;++i) {
        auto* b=child<TextButton>(panel,[&](const auto& c){return c.getButtonText()==String(i+1);});
        require(b && b->getWantsKeyboardFocus(),"numbered band is focusable");
        b->onClick();
        const auto v=proposed[i];
        f->setValue(v.hz,sendNotificationSync);
        g->setValue(v.db,sendNotificationSync);
        q->setValue(v.q,sendNotificationSync);
    }
    auto* save=child<TextButton>(panel,[](const auto& c){return c.getButtonText()==String::fromUTF8("保存草稿");});
    auto* bypass=child<TextButton>(panel,[](const auto& c){return c.getButtonText()==String::fromUTF8("旁通四段");});
    require(eq::isFlat(state()) && save && save->isEnabled() && bypass,"UI editing does not auto-commit");
    save->onClick();
    auto values=state();
    for (unsigned i=0;i<4;++i)
        require(std::abs(values[i].hz-proposed[i].hz)<1e-9 &&
                std::abs(values[i].q-proposed[i].q)<1e-9 &&
                std::abs(values[i].db-proposed[i].db)<1e-9,"saved all four native control values");
    if (argc==2) {
        const auto preview=panel.createComponentSnapshot(panel.getLocalBounds(),true,1.f);
        require(preview.isValid() && preview.getWidth()==895,"actual JUCE raster");
        FileOutputStream file(File::getCurrentWorkingDirectory().getChildFile(argv[1]));
        require(file.openedOk() && PNGImageFormat().writeImageToStream(preview,file),"save fixture render");
    }
    bypass->onClick(); save->onClick();
    require(eq::isFlat(state()),"committed bypass writes gains to zero");
    bypass->onClick(); save->onClick();
    require(state()==values,"session bypass undo restores earlier values");
    // Exercise JUCE's editable text path, not only slider notifications.
    f->showTextBox();
    auto* textField=child<TextEditor>(*f,[](const auto&){return true;});
    require(textField,"actual JUCE frequency editor");
    textField->setText("7800 Hz",false);
    f->hideTextBox(false);
    save->onClick();
    require(std::abs(state()[3].hz-7800)<1e-9,"native typed Hz accepted");
    // Programmatic JUCE mouse events exercising actual component handlers.
    auto area=panel.getLocalBounds().reduced(8,5);
    area.removeFromTop(25);
    area.removeFromRight(jlimit(215,300,panel.getWidth()/3));
    area.removeFromRight(9); area.removeFromBottom(18);
    const auto graph=area.withTrimmedLeft(31).withTrimmedTop(3);
    const auto at=[&](double hz,double db) {
        return Point<float>{static_cast<float>(graph.getX()+eq::frequencyUnit(hz)*graph.getWidth()),
            static_cast<float>(graph.getY()+.5*(1-db/eq::graphMaxDb)*graph.getHeight())};
    };
    const auto from=at(7800,-1.9),to=at(8800,2.6);
    const auto click=[&](Point<float> p,bool drag) {
        return MouseEvent(Desktop::getInstance().getMainMouseSource(),p,ModifierKeys::leftButtonModifier,
            1,0,0,0,0,&panel,&panel,Time::getCurrentTime(),from,Time::getCurrentTime(),1,drag);
    };
    panel.mouseDown(click(from,false)); panel.mouseDrag(click(to,true)); panel.mouseUp(click(to,true));
    save->onClick();
    require(std::abs(state()[3].hz-8800)<2 && std::abs(state()[3].db-2.6)<.001 &&
            state()[0]==values[0] && state()[1]==values[1] && state()[2]==values[2],
            "drag changes just the selected peak Hz and gain");
    owner.streaming(scene::Activity::busy);
    panel.follow(state(),false);
    require(!f->isEnabled() && !g->isEnabled() && !save->isEnabled(),"busy disables the controls");
    std::puts("PASS actual JUCE controls: 4 band values, typed Hz, graph drag, explicit stopped commit, bypass/undo and lock; no device.");
    return 0;
} catch(const std::exception& e) {
    std::fprintf(stderr,"%s\n",e.what()); return 1;
}
