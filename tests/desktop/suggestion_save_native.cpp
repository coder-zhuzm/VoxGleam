// Synthetic native JUCE panel + in-app file chooser. No devices, microphone,
// model, subprocess launch from the app or real source audio. Clipboard
// tests must run only in a disposable isolated display/session.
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
    explicit Fixture(File root,bool clipboard,bool hosted)
        : root_(std::move(root)),testClipboard_(clipboard),hosted_(hosted),panel_(target_) {
        addAndMakeVisible(panel_);
        if (testClipboard_) SystemClipboard::copyTextToClipboard("synthetic-unchanged");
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
        if (hosted_) {
            const auto receipt=root_.getChildFile("result.txt");
            const auto record=ok ? String("D7_NATIVE_DIALOGS_PASS") :
                String("D7_NATIVE_DIALOGS_FAIL step=")+String(step_)+" "+note;
            // Windows GUI-subsystem processes may not expose stderr in some
            // harnesses. Emit an independent, local test result after all checks.
            if (receipt.exists() || !receipt.replaceWithText(record+"\n",false,false,"\n")) ok=false;
        }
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
    void grabCapture(const char* name="save-panel-synthetic.png",Image picture={}) {
        if (hosted_) return; // No screenshots from disposable-runner mode.
        if (!picture.isValid()) picture=panel_.createComponentSnapshot(panel_.getLocalBounds());
        FileOutputStream out(root_.getChildFile(name));
        if (out.openedOk()) PNGImageFormat().writeImageToStream(picture,out);
    }
    void timerCallback() override {
        if (++ticks_>180) return done(false,"timed out on synthetic UI sequence");
#if JUCE_MAC
        if (hosted_ && step_==0 && panel_.isShowing()) {
            // Direct fixture launches/triggerClick bypass JUCE's physical
            // mouse-down path that activates a foreground macOS application.
            // Establish that normal precondition in the disposable runner,
            // but keep the actual editor-focus assertion below.
            if (!requestedHostedActivation_) {
                requestedHostedActivation_=true;
                Process::makeForegroundProcess();
                getTopLevelComponent()->toFront(true);
            }
            if (!Process::isForegroundProcess() || !getPeer() || !getPeer()->isFocused()) {
                if (ticks_>=44) return done(false,"hosted-mac-window-not-active");
                return;
            }
        }
#endif
        auto* validate=action("suggest.validate");
        auto* apply=action("suggest.apply");
        auto* save=action("suggest.save");
        auto* undo=action("suggest.undo");
        auto* discard=action("suggest.discard");
        auto* open=action("suggest.open");
        auto* copy=action("suggest.copy-draft");
        auto* input=dynamic_cast<TextEditor*>(panel_.findChildWithID("suggest.input"));
        auto* diff=dynamic_cast<TableListBox*>(panel_.findChildWithID("suggest.diff"));
        auto* caption=dynamic_cast<Label*>(panel_.findChildWithID("suggest.diff-caption"));
        if (!validate || !apply || !save || !undo || !discard || !open || !copy || !input || !diff || !caption)
            return done(false,"missing panel controls");
        switch (step_) {
            case 0:
                if (!panel_.isShowing()) return;
                panel_.refreshActions();
                if (save->isEnabled() || copy->isEnabled()) return done(false,"blank state must not save or copy");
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
                input->setText(R"({"schemaVersion":1,"params":{"eq[0].hz":2e3}})");
                step_=124; break;
            case 124:
                if (!status("重新校验")) return;
                validate->triggerClick(); ++step_; break;
            case 125:
                if (!status("不加引号或指数")) return;
                if (!status("eq[0].hz") || status("2e3") ||
                    input->getHighlightedText()!=R"("eq[0].hz")" || apply->isEnabled() || target_.revision!=1)
                    return done(false,"numeric spelling leaked or did not mark its safe field");
                if (!hosted_) decimalSnapshot_=panel_.createComponentSnapshot(panel_.getLocalBounds());
                input->setText(R"({"schemaVersion":1,"params":{"eq[1].hz":0,"eq[1].db":1.25}})");
                ++step_; break;
            case 126:
                if (!status("重新校验")) return;
                validate->triggerClick(); ++step_; break;
            case 127:
                if (!status("EQ 2 先设频率")) return;
                if (!status("增益设为 0") || input->getHighlightedText()!="0" ||
                    apply->isEnabled() || target_.revision!=1)
                    return done(false,"EQ dependency did not explain how to fix the disabled band");
                input->setText(R"({"schemaVersion":1,"params":{"hpfHz":75,"eq[0].db":-4.5}})");
                step_=106; break;
            case 106:
                if (!status("重新校验")) return;
                validate->triggerClick(); ++step_; break;
            case 107:
                if (!status("eq[0].db") || !status("-3 至 3")) return;
                if (apply->isEnabled()) return done(false,"invalid-preview-allowed-apply");
                if (save->isEnabled()) return done(false,"invalid-preview-allowed-save");
                if (target_.revision!=1) return done(false,"invalid-preview-mutated-draft");
                if (input->getHighlightedText()!="-4.5") return done(false,"out-of-range-number-not-selected");
                if (!input->hasKeyboardFocus(true)) return done(false,"out-of-range-editor-not-focused");
                input->insertTextAtCaret("-1.25");
                step_=1; break;
            case 1:
                if (!validate->isEnabled()) return;
                validate->triggerClick(); ++step_; break;
            case 2:
                if (!apply->isEnabled()) return;
                if (save->isEnabled() || copy->isEnabled() || (testClipboard_ &&
                    SystemClipboard::getTextFromClipboard()!="synthetic-unchanged"))
                    return done(false,"unaccepted preview must not save or copy");
                apply->triggerClick(); ++step_; break;
            case 3:
                if (!save->isEnabled()) return;
                if (!copy->isEnabled()) return done(false,"accepted draft must permit copy");
                if (!testClipboard_) {
                    static_cast<Component*>(save)->keyPressed(KeyPress(KeyPress::spaceKey)); ++step_; break;
                }
                if (SystemClipboard::getTextFromClipboard()!="synthetic-unchanged")
                    return done(false,"apply must not copy automatically");
                static_cast<Component*>(copy)->keyPressed(KeyPress(KeyPress::spaceKey)); step_=108; break;
            case 108: {
                if (!status("已复制草稿数值 · 未发送")) return;
                const auto copied=SystemClipboard::getTextFromClipboard();
                if (!copied.contains(R"("kind":"offline-draft-context")") ||
                    !copied.contains(R"("hpfHz": 75.000000)") || copied.contains("outputDb") ||
                    target_.revision!=2 || target_.params.hpfHz!=75 || root_.getNumberOfChildFiles(File::findFiles)!=0)
                    return done(false,"copy did not produce a read-only context");
                copied_=copied;
                input->setText(copied); step_=109; break;
            }
            case 109:
                if (!validate->isEnabled()) return;
                validate->triggerClick(); step_=110; break;
            case 110:
                if (!status("不允许")) return;
                if (apply->isEnabled() || target_.revision!=2 || target_.params.hpfHz!=75)
                    return done(false,"clipboard context accepted as an applicable suggestion");
                input->setText(R"({"schemaVersion":1,"params":{"hpfHz":75,"eq[0].db":-1.25}})");
                static_cast<Component*>(save)->keyPressed(KeyPress(KeyPress::spaceKey)); step_=4; break;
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
                grabCapture("paste-decimal-synthetic.png",decimalSnapshot_);
                if (!root_.getChildFile("old.json").replaceWithText(
                        R"({"schemaVersion":0,"params":{"hpfHz":88}})")) return done(false,"no synthetic old file");
                if (!root_.getChildFile("range.json").replaceWithText(
                        "{\n\"schemaVersion\":1,\n\"params\":{\n\"eq[0].db\":-4.5}}") ||
                    !root_.getChildFile("forbidden.json").replaceWithText(
                        "{\n\"schemaVersion\":1,\n\"params\":{\n\"private-name\":6}}"))
                    return done(false,"no synthetic file rejection fixtures");
                if (!root_.getChildFile("decimal.json").replaceWithText(
                        "{\n\"schemaVersion\":1,\n\"params\":{\n\"comp.attackMs\":1e2}}") ||
                    !root_.getChildFile("inactive.json").replaceWithText(
                        "{\n\"schemaVersion\":1,\n\"params\":{\n\"eq[0].hz\":0,\"eq[0].db\":1}}"))
                    return done(false,"no synthetic value-format fixtures");
                // Opening the exact export is a no-op, not a second Apply.
                if (diff->getNumRows()!=2) return done(false,"missing previously applied rows before reopening");
                open->triggerClick(); step_=132; break;
            }
            case 132:
                if (modalButton(true,"approved.json")) ++step_; break;
            case 133:
                if (!status("与当前参数相同")) return;
                if (diff->getNumRows()!=0) return done(false,"equal saved file displayed the old applied diff");
                if (!status("已打开") || caption->getText()!=String::fromUTF8("无参数差异") ||
                    target_.revision!=2 || target_.params.hpfHz!=75 || input->getText()!=approved_ ||
                    apply->isEnabled() || panel_.hasUnappliedPreview() ||
                    !save->isEnabled() || !copy->isEnabled() || !undo->isEnabled())
                    return done(false,"equal saved file lost the prior draft or armed a new Apply");
                // An edit must exit the empty result; new review works against
                // the same applied draft and can still be discarded.
                input->setText(R"({"schemaVersion":1,"params":{"hpfHz":97}})");
                validate->triggerClick(); step_=120; break;
            case 120:
                if (!apply->isEnabled()) return;
                if (undo->isEnabled() || save->isEnabled() || copy->isEnabled() ||
                    !discard->isShowing() || !discard->isEnabled() || discard->getBounds().isEmpty())
                    return done(false,"preview must offer discard instead of undoing the accepted version");
                static_cast<Component*>(discard)->keyPressed(KeyPress(KeyPress::spaceKey));
                ++step_; break;
            case 121:
                if (!status("已放弃预览")) return;
                if (target_.revision!=2 || target_.params.hpfHz!=75 || !input->getText().contains("97") ||
                    !input->hasKeyboardFocus(true) || discard->isVisible() || panel_.hasUnappliedPreview() ||
                    apply->isEnabled() || !save->isEnabled() || !copy->isEnabled() || !undo->isEnabled() ||
                    root_.getChildFile("approved.json").loadFileAsString()!=approved_ ||
                    (testClipboard_ && SystemClipboard::getTextFromClipboard()!=copied_))
                    return done(false,"discard changed a prior approval, editable text, file or clipboard");
                undo->triggerClick(); step_=8; break;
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
                    !apply->isEnabled() || !panel_.hasUnappliedPreview())
                    return done(false,"file open must only stage exact draft bytes");
                grabCapture("open-review-synthetic.png");
                discard->triggerClick(); step_=122; break;
            case 122:
                if (!status("已放弃预览")) return;
                if (target_.params.hpfHz!=0 || target_.revision!=beforeOpen_ || input->getText()!=approved_ ||
                    apply->isEnabled() || save->isEnabled() || copy->isEnabled() || undo->isEnabled() ||
                    panel_.hasUnappliedPreview())
                    return done(false,"discarding file preview must not create an accepted draft");
                validate->triggerClick(); ++step_; break;
            case 123:
                if (!apply->isEnabled()) return;
                open->triggerClick(); step_=13; break;
            case 13:
                if (modalButton(true,"old.json")) ++step_;
                break;
            case 14:
                if (!status("未打开")) return;
                if (apply->isEnabled() || target_.revision!=beforeOpen_ || input->getText()!=approved_)
                    return done(false,"old file must disarm earlier review without changing the draft/text");
                open->triggerClick(); step_=114; break;
            case 114:
                if (modalButton(true,"range.json")) ++step_;
                break;
            case 115: {
                if (!status("行 · eq[0].db")) return;
                if (!status("第 4 行") || !status("-3 至 3") || !status("未打开") || status("-4.5") ||
                    status("range.json") || apply->isEnabled() || panel_.hasUnappliedPreview() ||
                    input->getText()!=approved_ ||
                    target_.revision!=beforeOpen_)
                    return done(false,"file range hint leaked raw input or changed the draft");
                open->triggerClick(); ++step_; break;
            }
            case 116:
                if (modalButton(true,"forbidden.json")) ++step_;
                break;
            case 117:
                if (!status("不允许")) return;
                if (!status("第 4 行") || !status("未打开") || status("private-name") || status("forbidden.json") ||
                    apply->isEnabled() || input->getText()!=approved_ || target_.revision!=beforeOpen_)
                    return done(false,"forbidden file key leaked or left an Apply armed");
                open->triggerClick(); step_=128; break;
            case 128:
                if (modalButton(true,"decimal.json")) ++step_; break;
            case 129:
                if (!status("不加引号或指数")) return;
                if (!status("第 4 行") || !status("comp.attackMs") || !status("未打开") || status("1e2") ||
                    status("decimal.json") || apply->isEnabled() || input->getText()!=approved_ ||
                    target_.revision!=beforeOpen_)
                    return done(false,"decimal file diagnostic changed state or echoed payload");
                open->triggerClick(); ++step_; break;
            case 130:
                if (modalButton(true,"inactive.json")) ++step_; break;
            case 131:
                if (!status("EQ 1 先设频率")) return;
                if (!status("第 4 行") || !status("增益设为 0") || !status("未打开") ||
                    status("inactive.json") || apply->isEnabled() || input->getText()!=approved_ ||
                    target_.revision!=beforeOpen_)
                    return done(false,"dependent EQ file diagnostic changed state or echoed path");
                grabCapture("file-inactive-eq-synthetic.png");
                open->triggerClick(); step_=15; break;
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
                if (root_.getChildFile("stale.json").exists() || save->isEnabled() || copy->isEnabled() ||
                    target_.params.hpfHz!=75 || (testClipboard_ && SystemClipboard::getTextFromClipboard()!=copied_))
                    return done(false,"late source revision should prevent write/copy, not change draft");
                undo->triggerClick(); ++step_; break;
            case 22:
                if (target_.params.hpfHz!=0) return;
                if (save->isEnabled() || copy->isEnabled() || root_.getChildFile("approved.json").loadFileAsString()!=approved_)
                    return done(false,"undo rewrote previous explicitly saved file or allowed stale copy");
                return done(true,testClipboard_ ?
                    "real JUCE clipboard handoff, decimal/EQ diagnostics, validation, save/open, discard, cancel, stale refusal, Apply/undo" :
                    "real JUCE decimal/EQ diagnostics, validation, save/open, discard, cancel, stale refusal, Apply/undo (clipboard skipped)");
        }
    }
    File root_;
    const bool testClipboard_,hosted_;
#if JUCE_MAC
    bool requestedHostedActivation_{};
#endif
    rv::Target target_{{},rv::Transport::stopped,rv::Transport::stopped,1};
    desktop::SuggestionPanel panel_;
    String approved_,oldText_,copied_;
    Image decimalSnapshot_;
    std::uint64_t beforeOpen_{};
    bool source_{true},owner_{true},advanced_{};
    int step_{},ticks_{};
};

class FixtureWindow final : public DocumentWindow {
public:
    explicit FixtureWindow(const File& root,bool clipboard,bool hosted) : DocumentWindow("D7 synthetic draft copy",Colours::black,closeButton) {
        setUsingNativeTitleBar(false);
        setContentOwned(new Fixture(root,clipboard,hosted),true);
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
        const bool clipboard=args.size()==2 && args[1]=="--isolated-clipboard";
        const bool hosted=args.size()==2 && args[1]=="--hosted-gui";
        if ((!clipboard && !hosted && args.size()!=1) || !File(args[0]).isDirectory() ||
            (hosted && File(args[0]).getNumberOfChildFiles(File::findFilesAndDirectories)!=0)) {
            setApplicationReturnValue(2); quit(); return;
        }
        window_=std::make_unique<FixtureWindow>(File(args[0]),clipboard,hosted);
    }
    void shutdown() override { window_.reset(); }
private:
    std::unique_ptr<FixtureWindow> window_;
};
}
START_JUCE_APPLICATION(App)
