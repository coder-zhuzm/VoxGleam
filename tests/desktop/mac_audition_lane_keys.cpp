// Native opt-in Mac Workbench; only UI state is exercised. This test never
// enumerates a device, requests permission, opens an output, or plays audio.
#define VOXGLEAM_PROJECT_OPEN_FIXTURE 1
#include "apps/desktop/session.hpp"
#undef START_JUCE_APPLICATION
#define START_JUCE_APPLICATION(AppClass)
#include "apps/desktop/main.cpp"

namespace desktop {
struct ProjectOpenFixture {
    static void run() {
        Workbench w;
        auto clips=std::make_shared<ClipSet>();
        clips->count=3; clips->rate=48000; clips->length=8192;
        for (int i=0;i<3;++i) {
            clips->lanes[i].setSize(1,8192); clips->lanes[i].clear();
        }
        w.clipsReady=clips; w.pendingSeek=221; w.update();
        const auto check=[](bool pass,const char* msg) {
            if (!pass) throw std::runtime_error(msg);
        };
        const auto step=[&](Component& origin,int code) {
            return w.keyPressed(KeyPress(code,ModifierKeys{},0),&origin);
        };
        check(step(w.buttons[0],KeyPress::leftKey) && w.selected==2 &&
              step(w.buttons[2],KeyPress::rightKey) && w.selected==0 &&
              step(w.buttons[0],KeyPress::rightKey) && w.selected==1,
              "previous/next/wrap only among available anonymous lanes");
        check(!step(w.buttons[3],KeyPress::rightKey) && !step(w.wave,KeyPress::leftKey) &&
              !step(w.buttons[1],KeyPress::spaceKey) &&
              !w.keyPressed(KeyPress(KeyPress::rightKey,ModifierKeys::shiftModifier,0),&w.buttons[1]),
              "hidden lane, non-lane origin, transport and modified keys untouched");
        w.busy=true; w.update();
        check(!step(w.buttons[1],KeyPress::rightKey) && w.selected==1,"busy cannot select");
        w.busy=false; clips->count=1; w.update();
        check(!step(w.buttons[0],KeyPress::rightKey),"single candidate has no neighbour");
        check(!w.output.opened() && !w.output.player.isPlaying() && w.pendingSeek==221 &&
              !w.chosen && !w.revealed,"navigation changed transport or revealed a choice");
        std::puts("PASS Mac Workbench anonymous arrow routing: wrap, modifiers, focus scope, and silent selection");
    }
};
}
int main() try {
    juce::ScopedJuceInitialiser_GUI gui;
    desktop::ProjectOpenFixture::run();
    return 0;
} catch(const std::exception& e) {
    std::fprintf(stderr,"FAIL %s\n",e.what()); return 1;
}
