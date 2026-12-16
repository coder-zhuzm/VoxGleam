#include "apps/desktop/suggestion_panel.hpp"
#include <array>
#include <iostream>

namespace {
using namespace juce;
using namespace desktop::localSuggestion;

class Fixture final : public Component, private Timer {
public:
    Fixture() {
        setOpaque(true);
        for (auto* c:std::array<Component*,7>{&badge_,&open_,&sample_,&oversize_,&bad_,&lock_,&panel_})
            addAndMakeVisible(*c);
        badge_.setText("SYNTHETIC / OFFLINE",dontSendNotification);
        badge_.setColour(Label::textColourId,Colour::fromRGB(177,246,161));
        panel_.setVisible(false);
        open_.onClick=[this] {
            panel_.setVisible(!panel_.isVisible());
            if (panel_.isVisible()) panel_.focusPaste();
            else panel_.clearPaste();
        };
        sample_.onClick=[] {
            SystemClipboard::copyTextToClipboard(
                R"({
  "schemaVersion": 1,
  "params": {
    "hpfHz": 75,
    "eq[0].hz": 2200,
    "eq[0].db": -1.25,
    "comp.ratio": 1.5
  }
})");
        };
        bad_.onClick=[] {
            SystemClipboard::copyTextToClipboard(
                R"({"schemaVersion":1,"params":{"hpfHz":75,"outputDb":5}})");
        };
        oversize_.onClick=[] {
            SystemClipboard::copyTextToClipboard(String::repeatedString(" ",4096)+"A");
        };
        lock_.onClick=[this] {
            target_.recording=target_.recording==Transport::stopped ? Transport::active : Transport::stopped;
            ++target_.revision;
            panel_.refreshTarget();
        };
        setSize(800,450);
        startTimerHz(30);
    }
    void paint(Graphics& g) override { g.fillAll(Colour::fromRGB(12,22,25)); }
    void resized() override {
        auto r=getLocalBounds();
        auto top=r.removeFromTop(36).reduced(10,4);
        const bool compact=getWidth()<630;
        badge_.setText(compact?"SYNTHETIC":"SYNTHETIC / OFFLINE",dontSendNotification);
        badge_.setBounds(top.removeFromLeft(compact?105:181));
        const int width=(std::min)(94,top.getWidth()/5);
        for (auto* b:{&open_,&sample_,&bad_,&oversize_,&lock_})
            b->setBounds(top.removeFromLeft(width));
        panel_.setBounds(r);
    }
private:
    void timerCallback() override {
        const auto* focus=Component::getCurrentlyFocusedComponent();
        const auto emit=[&](const char* id) {
            const auto* c=panel_.findChildWithID(id);
            return c && c->isEnabled() ? "1" : "0";
        };
        const auto* status=dynamic_cast<Label*>(panel_.findChildWithID("suggest.status"));
        const auto* input=dynamic_cast<TextEditor*>(panel_.findChildWithID("suggest.input"));
        auto* table=dynamic_cast<TableListBox*>(panel_.findChildWithID("suggest.diff"));
        const auto state=String(panel_.isVisible()?"open":"closed")+" rev="+String(static_cast<int>(target_.revision))+
                         " hpf="+String(target_.params.hpfHz,1)+" eq="+String(target_.params.eq[0].db,2)+
                         " lock="+(target_.recording==Transport::active?"1":"0")+
                         " valid="+emit("suggest.validate")+" apply="+emit("suggest.apply")+" undo="+emit("suggest.undo")+
                         " rows="+String(table?table->getNumRows():-1)+
                         " chars="+String(input?input->getTotalNumChars():-1)+
                         " focus="+(focus?focus->getComponentID():String{})+
                         " status="+(status?status->getText():String{});
        if (state!=last_) { std::cerr<<state<<std::endl; last_=state; }
    }
    Target target_{{},Transport::stopped,Transport::stopped,1};
    Label badge_;
    TextButton open_{"Review"},sample_{"Sample"},oversize_{"Oversize"},bad_{"Invalid"},lock_{"Record lock"};
    desktop::SuggestionPanel panel_{target_};
    String last_;
};

class Window final : public DocumentWindow {
public:
    Window() : DocumentWindow("VoxGleam suggestion test",Colours::black,DocumentWindow::closeButton) {
        setUsingNativeTitleBar(false);
        setContentOwned(new Fixture(),true);
        setResizable(true,false);
        setResizeLimits(510,420,1120,800);
        centreWithSize(800,474);
        setVisible(true);
    }
    void closeButtonPressed() override { JUCEApplication::getInstance()->systemRequestedQuit(); }
};

class FixtureApp final : public JUCEApplication {
public:
    const String getApplicationName() override { return "VoxGleam Suggestion Fixture"; }
    const String getApplicationVersion() override { return "1"; }
    void initialise(const String&) override { window_=std::make_unique<Window>(); }
    void shutdown() override { window_.reset(); }
    void systemRequestedQuit() override { quit(); }
private:
    std::unique_ptr<Window> window_;
};
}
START_JUCE_APPLICATION(FixtureApp)
