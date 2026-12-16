#include "apps/desktop/trial_feature_panel.hpp"
#include <iostream>

namespace {
using namespace juce;
using namespace voxgleam::app::trial;

class Fixture final : public Component, private Timer {
public:
    explicit Fixture(const std::filesystem::path& source)
        : bound_{source,voxgleam::app::detail::WavSource(source).info.revision,{0,240000},{},1},
          panel_([this]()->std::optional<Selection>{return bound_;},[]{return Aim::clarity;}) {
        addAndMakeVisible(tag_);
        addAndMakeVisible(change_);
        addAndMakeVisible(reset_);
        addAndMakeVisible(panel_);
        tag_.setText("SYNTHETIC ONLY",dontSendNotification);
        tag_.setColour(Label::textColourId,Colour::fromRGB(177,246,161));
        change_.onClick=[this] {
            ++bound_.ownerEpoch;
            panel_.invalidateSelection();
        };
        reset_.onClick=[] { SystemClipboard::copyTextToClipboard("clipboard-sentinel"); };
        reset_.onClick();
        setSize(620,358);
        startTimerHz(25);
    }
    void paint(Graphics& g) override { g.fillAll(Colour::fromRGB(14,22,25)); }
    void resized() override {
        auto r=getLocalBounds();
        auto bar=r.removeFromTop(38).reduced(10,5);
        tag_.setBounds(bar.removeFromLeft(158));
        change_.setBounds(bar.removeFromLeft(119));
        bar.removeFromLeft(6);
        reset_.setBounds(bar.removeFromLeft(116));
        panel_.setBounds(r);
    }
private:
    void timerCallback() override {
        const auto clip=SystemClipboard::getTextFromClipboard();
        if (clip!=lastClip_) {
            std::cerr<<"CLIP "<<clip<<std::endl;
            lastClip_=clip;
        }
        const auto* copy=panel_.findChildWithID("trial.copy");
        const auto* note=dynamic_cast<Label*>(panel_.findChildWithID("trial.note"));
        const auto state=String("STATE epoch=")+String(static_cast<int>(bound_.ownerEpoch))+
                         " ready="+(copy&&copy->isEnabled()?"yes":"no")+
                         " "+(note?note->getText():String{});
        if (state!=lastState_) { lastState_=state; std::cerr<<state<<std::endl; }
    }
    Selection bound_;
    Label tag_;
    TextButton change_{"Change selection"},reset_{"Reset clipboard"};
    desktop::TrialFeaturePanel panel_;
    String lastClip_,lastState_;
};
class Window final : public DocumentWindow {
public:
    explicit Window(const std::filesystem::path& path)
        : DocumentWindow("VoxGleam trial feature fixture",Colours::black,DocumentWindow::closeButton) {
        setUsingNativeTitleBar(false);
        setContentOwned(new Fixture(path),true);
        centreWithSize(620,382);
        setVisible(true);
    }
    void closeButtonPressed() override { JUCEApplication::getInstance()->systemRequestedQuit(); }
};
class App final : public JUCEApplication {
public:
    const String getApplicationName() override { return "VoxGleam trial feature fixture"; }
    const String getApplicationVersion() override { return "1"; }
    void initialise(const String&) override {
        const auto args=getCommandLineParameterArray();
        if (args.size()!=1) { quit(); return; }
        window_=std::make_unique<Window>(std::filesystem::absolute(args[0].toStdString()));
    }
    void shutdown() override { window_.reset(); }
private:
    std::unique_ptr<Window> window_;
};
}
START_JUCE_APPLICATION(App)
