// Synthetic native JUCE panel + in-app file chooser. No devices, microphone,
// model, subprocess launch from the app, real source audio or clipboard.
#include "apps/desktop/suggestion_panel.hpp"

#include <iostream>
#include <memory>

namespace {
using namespace juce;
namespace rv=desktop::localSuggestion;

template <typename T,typename Match>
T* descend(Component& root,Match match) {
    if (auto* item=dynamic_cast<T*>(&root); item && match(*item)) return item;
    for (auto* child:root.getChildren())
        if (auto* found=descend<T>(*child,match)) return found;
    return nullptr;
}

class Fixture final : public Component,private Timer {
public:
    explicit Fixture(File root) : root_(std::move(root)),panel_(target_) {
        addAndMakeVisible(panel_);
        panel_.bindReviewGuards([this] { return owner_; },[this] { return source_; });
        setSize(520,440);
        startTimer(70);
    }
    void resized() override { panel_.setBounds(getLocalBounds()); }
private:
    TextButton* action(const char* id) const {
        return dynamic_cast<TextButton*>(panel_.findChildWithID(id));
    }
    const Label* label() const { return dynamic_cast<Label*>(panel_.findChildWithID("suggest.status")); }
    bool status(const char* value) const { return label() && label()->getText().contains(String::fromUTF8(value)); }
    void done(bool ok,const char* note) {
        stopTimer();
        std::cerr<<(ok?"PASS ":"FAIL ")<<note<<std::endl;
        JUCEApplicationBase::getInstance()->setApplicationReturnValue(ok?0:1);
        JUCEApplicationBase::getInstance()->systemRequestedQuit();
    }
    bool modalButton(bool save,const char* filename=nullptr) {
        auto* dialog=Component::getCurrentlyModalComponent();
        if (!dialog) return false;
        auto* browser=descend<FileBrowserComponent>(*dialog,[](auto&){return true;});
        if (!browser) return false;
        if (filename) {
            if (browser->getRoot()!=root_) browser->setRoot(root_);
            browser->setFileName(filename);
        }
        const auto title=save?browser->getActionVerb():String("Cancel");
        auto* button=descend<TextButton>(*dialog,[&](TextButton& b){return b.getButtonText()==title;});
        if (!button || !button->isEnabled()) return false;
        button->triggerClick();
        return true;
    }
    void grabCapture(const char* name="save-panel-synthetic.png") {
        const auto picture=panel_.createComponentSnapshot(panel_.getLocalBounds());
        FileOutputStream out(root_.getChildFile(name));
        if (out.openedOk()) PNGImageFormat().writeImageToStream(picture,out);
    }
    void timerCallback() override {
        if (++ticks_>180) return done(false,"timed out on synthetic UI sequence");
        auto* validate=action("suggest.validate");
        auto* apply=action("suggest.apply");
        auto* save=action("suggest.save");
        auto* undo=action("suggest.undo");
        auto* open=action("suggest.open");
        auto* input=dynamic_cast<TextEditor*>(panel_.findChildWithID("suggest.input"));
        if (!validate || !apply || !save || !undo || !open || !input)
            return done(false,"missing panel controls");
        switch (step_) {
            case 0:
                if (!panel_.isShowing()) return;
                panel_.refreshActions();
                if (save->isEnabled()) return done(false,"blank state must not save");
                input->setText(R"({"schemaVersion":1,"params":{"hpfHz":75,"eq[0].db":-1.25}})");
                step_=100; break;
            case 100:
                if (!validate->isEnabled()) return;
                validate->triggerClick(); ++step_; break;
            case 101:
                if (!apply->isEnabled()) return;
                input->setText(String::fromUTF8(R"({"schemaVersion":1,"params":{"敏感字段":42}})"));
                ++step_; break;
            case 102:
                if (apply->isEnabled() || !validate->isEnabled()) return;
                validate->triggerClick(); ++step_; break;
            case 103:
                if (!status("不允许")) return;
                if (input->getHighlightedText()!=String::fromUTF8(R"("敏感字段")") || status("敏感字段") ||
                    apply->isEnabled() || target_.revision!=1) return done(false,"unsafe key location or echo");
                input->setText(R"({"schemaVersion":1,"params":{"hpfHz":70,"hpfHz":80}})");
                ++step_; break;
            case 104:
                if (!status("重新校验")) return;
                validate->triggerClick(); ++step_; break;
            case 105:
                if (!status("重复")) return;
                if (input->getHighlightedRegion().getStart()!=input->getText().lastIndexOf(R"("hpfHz")") ||
                    apply->isEnabled()) return done(false,"wrong duplicate key highlighted");
                input->setText(R"({"schemaVersion":1,"params":{"hpfHz":75,"eq[0].db":-4.5}})");
                ++step_; break;
            case 106:
                if (!status("重新校验")) return;
                validate->triggerClick(); ++step_; break;
            case 107:
                if (!status("eq[0].db") || !status("-3 至 3")) return;
                if (input->getHighlightedText()!="-4.5" || !input->hasKeyboardFocus(true) || apply->isEnabled() ||
                    save->isEnabled() || target_.revision!=1) return done(false,"invalid range accepted or not selected");
                input->insertTextAtCaret("-1.25");
                step_=1; break;
            case 1:
                if (!validate->isEnabled()) return;
                validate->triggerClick(); ++step_; break;
            case 2:
                if (!apply->isEnabled()) return;
                if (save->isEnabled()) return done(false,"unaccepted preview cannot be saved");
                apply->triggerClick(); ++step_; break;
            case 3:
                if (!save->isEnabled()) return;
                static_cast<Component*>(save)->keyPressed(KeyPress(KeyPress::spaceKey)); ++step_; break;
            case 4:
                if (modalButton(false)) ++step_;
                break;
            case 5:
                if (!status("已取消")) return;
                if (root_.getNumberOfChildFiles(File::findFiles)!=0) return done(false,"cancel wrote data");
                save->triggerClick(); ++step_; break;
            case 6:
                if (modalButton(true,"approved.json")) ++step_;
                break;
            case 7: {
                if (!status("已另存参数")) return;
                const auto file=root_.getChildFile("approved.json");
                if (target_.params.hpfHz!=75 || !file.existsAsFile() ||
                    !file.loadFileAsString().contains("\"hpfHz\": 75.000000")) return done(false,"saved wrong object");
                approved_=file.loadFileAsString();
                grabCapture();
                if (!root_.getChildFile("old.json").replaceWithText(
                        R"({"schemaVersion":0,"params":{"hpfHz":88}})")) return done(false,"no synthetic old file");
                undo->triggerClick(); ++step_; break;
            }
            case 8:
                if (target_.params.hpfHz!=0 || !open->isEnabled()) return;
                oldText_=input->getText();
                beforeOpen_=target_.revision;
                static_cast<Component*>(open)->keyPressed(KeyPress(KeyPress::spaceKey)); ++step_; break;
            case 9:
                if (modalButton(false)) ++step_;
                break;
            case 10:
                if (!status("草稿未修改")) return;
                if (input->getText()!=oldText_ || target_.revision!=beforeOpen_ || apply->isEnabled())
                    return done(false,"cancel changed proposal or draft");
                open->triggerClick(); ++step_; break;
            case 11:
                if (modalButton(true,"approved.json")) ++step_;
                break;
            case 12:
                if (!status("已打开")) return;
                if (target_.params.hpfHz!=0 || target_.revision!=beforeOpen_ || input->getText()!=approved_ ||
                    !apply->isEnabled()) return done(false,"file open must only stage exact draft bytes");
                grabCapture("open-review-synthetic.png");
                open->triggerClick(); ++step_; break;
            case 13:
                if (modalButton(true,"old.json")) ++step_;
                break;
            case 14:
                if (!status("未打开")) return;
                if (apply->isEnabled() || target_.revision!=beforeOpen_ || input->getText()!=approved_)
                    return done(false,"old file must disarm earlier review without changing the draft/text");
                open->triggerClick(); ++step_; break;
            case 15:
                if (!Component::getCurrentlyModalComponent()) return;
                if (!advanced_) {
                    advanced_=true;
                    ++target_.revision; // Authoritative draft change while this picker was open.
                    beforeOpen_=target_.revision;
                }
                if (modalButton(true,"approved.json")) ++step_;
                break;
            case 16:
                if (!status("草稿已变化")) return;
                if (target_.params.hpfHz!=0 || apply->isEnabled() || target_.revision!=beforeOpen_)
                    return done(false,"late chooser result changed the draft");
                open->triggerClick(); ++step_; break;
            case 17:
                if (modalButton(true,"approved.json")) ++step_;
                break;
            case 18:
                if (!status("已打开") || !apply->isEnabled()) return;
                if (target_.params.hpfHz!=0) return done(false,"unexpected automatic Apply");
                apply->triggerClick(); ++step_; break;
            case 19:
                if (target_.params.hpfHz!=75 || !save->isEnabled()) return;
                save->triggerClick(); ++step_; break;
            case 20:
                if (!Component::getCurrentlyModalComponent()) return;
                source_=false;
                if (modalButton(true,"stale.json")) ++step_;
                break;
            case 21:
                if (!status("未保存")) return;
                if (root_.getChildFile("stale.json").exists() || save->isEnabled() || target_.params.hpfHz!=75)
                    return done(false,"late source revision should prevent write, not change draft");
                undo->triggerClick(); ++step_; break;
            case 22:
                if (target_.params.hpfHz!=0) return;
                if (save->isEnabled() || root_.getChildFile("approved.json").loadFileAsString()!=approved_)
                    return done(false,"undo rewrote previous explicitly saved file");
                return done(true,"real JUCE save-open round trip; cancel, old/stale refusal, explicit Apply and undo");
        }
    }
    File root_;
    rv::Target target_{{},rv::Transport::stopped,rv::Transport::stopped,1};
    desktop::SuggestionPanel panel_;
    String approved_,oldText_;
    std::uint64_t beforeOpen_{};
    bool source_{true},owner_{true},advanced_{};
    int step_{},ticks_{};
};

class FixtureWindow final : public DocumentWindow {
public:
    explicit FixtureWindow(const File& root) : DocumentWindow("D7 synthetic draft copy",Colours::black,closeButton) {
        setUsingNativeTitleBar(false);
        setContentOwned(new Fixture(root),true);
        centreWithSize(520,462);
        setVisible(true);
    }
    void closeButtonPressed() override { JUCEApplicationBase::getInstance()->systemRequestedQuit(); }
};

class App final : public JUCEApplication {
public:
    const String getApplicationName() override { return "VoxGleam synthetic suggestion save"; }
    const String getApplicationVersion() override { return "1"; }
    void initialise(const String&) override {
        const auto args=getCommandLineParameterArray();
        if (args.size()!=1 || !File(args[0]).isDirectory()) { setApplicationReturnValue(2); quit(); return; }
        window_=std::make_unique<FixtureWindow>(File(args[0]));
    }
    void shutdown() override { window_.reset(); }
private:
    std::unique_ptr<FixtureWindow> window_;
};
}
START_JUCE_APPLICATION(App)
