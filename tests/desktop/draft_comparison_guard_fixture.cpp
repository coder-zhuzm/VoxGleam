// Synthetic local Workbench: no native outputs, no real file chooser, no devices.
#include <array>
#include <memory>
#define VOXGLEAM_PROJECT_OPEN_FIXTURE 1
#include "apps/desktop/session.hpp"
#undef START_JUCE_APPLICATION
#define START_JUCE_APPLICATION(AppClass)
#include "apps/desktop/main.cpp"

namespace desktop::draftUI {
struct DraftComparisonFixture final : private Timer {
    static Draft::Selection makeSelection(const File& source) {
        const auto meta=api::inspectWav(nativePath(source));
        return {nativePath(source),meta.revision,{0,meta.totalFrames},{}};
    }
    DraftComparisonFixture(const File& source,const File& out)
        : pane(makeSelection(source),1,trial::Aim::natural,tr("合成测试"),[]{return true;}),
          window("VoxGleam Draft Fixture",Colours::black,DocumentWindow::closeButton), directory(out) {
        window.setContentNonOwned(&pane,false);
        window.setVisible(true);
        startTimer(30);
    }
    int code=1;
private:
    static void expect(bool ok,const char* what) { if(!ok) throw std::runtime_error(what); }
    TextButton& action(const char* id) {
        auto* button=dynamic_cast<TextButton*>(pane.panel_.findChildWithID(id));
        expect(button!=nullptr,"missing action");
        return *button;
    }
    void stage(const char* value) {
        auto* input=dynamic_cast<TextEditor*>(pane.panel_.findChildWithID("suggest.input"));
        expect(input!=nullptr,"missing editor");
        input->setText(value,true);
        action("suggest.validate").onClick();
        expect(pane.panel_.hasUnappliedPreview(),"expected actual unapplied preview");
    }
    static std::array<MemoryBlock,3> comparisonBytes(const File& output) {
        std::array<MemoryBlock,3> bytes;
        const char* names[]={"A.wav","B.wav","levels.json"};
        for(size_t i=0;i<bytes.size();++i)
            expect(output.getChildFile(names[i]).loadFileAsData(bytes[i]) && bytes[i].getSize()>0,
                   "missing comparison data");
        return bytes;
    }
    void apply() {
        action("suggest.apply").onClick();
        expect(!pane.panel_.hasUnappliedPreview(),"applied preview clears");
    }
    void done() {
        stopTimer();
        MessageManager::getInstance()->stopDispatchLoop();
    }
    void timerCallback() override {
        try {
            expect(++ticks<700,"GUARD fixture timed out");
            switch(step) {
            case 0: {
                if(!pane.isShowing()) return;
                stage(R"({"schemaVersion":1,"params":{"comp.attackMs":36}})");
                {
                    auto* caption=dynamic_cast<Label*>(pane.panel_.findChildWithID("suggest.diff-caption"));
                    expect(caption && caption->getText().contains(tr("仅存储值变化")),"inactive delta labelled before apply");
                    apply(); pane.updateButtons();
                    expect(action("suggest.save").isEnabled() && action("suggest.copy-draft").isEnabled() &&
                           caption->getText().contains(tr("仅存储值变化")) &&
                           !pane.render_.isEnabled() && pane.render_.getButtonText()==tr("与原声处理相同"),
                           "stored-only settings can be saved, not rendered");
                    pane.chooseFolder(); pane.render(directory);
                    expect(!pane.chooser_ && !pane.busy_ && !pane.receipt_ &&
                           !pane.draft_.authorize(nativePath(directory.getChildFile("not-rendered")),Draft::Consent::confirmedLocally) &&
                           directory.getNumberOfChildFiles(File::findFilesAndDirectories)==0,
                           "inactive chain opened a chooser, accepted a job, or wrote files");
                }
                stage(R"({"schemaVersion":1,"params":{"hpfHz":75}})");
                apply();
                pane.updateButtons();
                expect(pane.render_.isEnabled(),"applied draft eligible");
                stage(R"({"schemaVersion":1,"params":{"comp.attackMs":42}})");
                apply(); pane.updateButtons();
                auto* delta=dynamic_cast<Label*>(pane.panel_.findChildWithID("suggest.diff-caption"));
                expect(delta && delta->getText().contains(tr("仅存储值变化")) && pane.render_.isEnabled(),
                       "inactive last edit must not suppress active high-pass vs dry");
                appliedRevision=pane.draft_.editor().revision;
                pane.render(directory);
                expect(pane.busy_,"first real render started");
                ++step; return;
            }
            case 1:
                if(pane.busy_) return;
                expect(pane.receipt_ && pane.receipt_->revision()==appliedRevision,"first render receipt");
                firstOutput=asFile(pane.receipt_->path());
                firstBytes=comparisonBytes(firstOutput);
                stage(R"({"schemaVersion":1,"params":{"hpfHz":100}})");
                // The timer may not yet have updated the displayed enabled bit;
                // both entry points must independently reject the stale action.
                pane.chooseFolder();
                expect(!pane.chooser_,"unapplied review cannot open a new chooser");
                pane.render(directory);
                expect(!pane.busy_ && pane.receipt_ && pane.receipt_->revision()==appliedRevision,
                       "direct render also refuses without altering prior receipt");
                pane.updateButtons();
                expect(!pane.render_.isEnabled() && !pane.reveal_.isEnabled() &&
                       pane.draft_.editor().params.hpfHz==75 && pane.draft_.editor().revision==appliedRevision &&
                       directory.getNumberOfChildFiles(File::findDirectories)==1,
                       "no new files, no stale replay and no automatic application");
                expect(!action("suggest.undo").isEnabled() && action("suggest.discard").isShowing() &&
                       action("suggest.discard").isEnabled(),"abandoning a preview is not Undo");
                action("suggest.undo").onClick(); // A late invocation must also be inert.
                expect(pane.panel_.hasUnappliedPreview() && pane.draft_.editor().revision==appliedRevision,
                       "preview protects prior draft from undo");
                {
                    const auto lateApply=action("suggest.apply").onClick;
                    const auto lateDiscard=action("suggest.discard").onClick;
                    action("suggest.apply").triggerClick(); // Queued by keyboard/accessibility.
                    action("suggest.discard").triggerClick();
                    action("suggest.discard").onClick();
                    pane.updateButtons();
                    expect(!pane.panel_.hasUnappliedPreview() && pane.render_.isEnabled() &&
                           pane.reveal_.isEnabled() && pane.receipt_ && pane.draft_.isCurrent(*pane.receipt_) &&
                           pane.draft_.editor().params.hpfHz==75 && pane.draft_.editor().revision==appliedRevision &&
                           action("suggest.undo").isEnabled() && action("suggest.save").isEnabled() &&
                           action("suggest.copy-draft").isEnabled() && !action("suggest.apply").isEnabled() &&
                           directory.getNumberOfChildFiles(File::findDirectories)==1,
                           "discard must restore the same draft, actions and A/B receipt");
                    action("suggest.validate").onClick(); // Reuse the very same retained input.
                    lateApply();
                    lateDiscard();
                }
                expect(MessageManager::callAsync([ready=drained]{ *ready=true; }),"cannot queue UI barrier");
                ++step; return;
            case 2:
                if (!*drained) return;
                expect(comparisonBytes(firstOutput)==firstBytes,"discard changed earlier comparison files");
                expect(pane.panel_.hasUnappliedPreview() && action("suggest.apply").isEnabled() &&
                       pane.draft_.editor().params.hpfHz==75 && pane.draft_.editor().revision==appliedRevision,
                       "stale actions cannot accept or discard even an identical new preview");
                apply();
                pane.updateButtons();
                expect(pane.render_.isEnabled() && !pane.reveal_.isEnabled() &&
                       pane.draft_.editor().params.hpfHz==100,"only explicit application allows new comparison");
                pane.render(directory);
                expect(pane.busy_,"new applied render started");
                ++step; return;
            case 3:
                if(pane.busy_) return;
                expect(pane.receipt_ && pane.receipt_->revision()!=appliedRevision &&
                       pane.receipt_->revision()==pane.draft_.editor().revision &&
                       directory.getNumberOfChildFiles(File::findDirectories)==2 &&
                       comparisonBytes(firstOutput)==firstBytes,
                       "only newly applied revision rendered");
                std::cout<<"PASS pending guard; discard restores prior A/B, stale callbacks blocked, new Apply renders second comparison\n";
                code=0;
                done();
            }
        } catch(const std::exception& e) {
            std::cerr<<"FAIL "<<e.what()<<std::endl;
            done();
        }
    }
    Pane pane;
    DocumentWindow window;
    File directory,firstOutput;
    std::array<MemoryBlock,3> firstBytes;
    std::shared_ptr<bool> drained=std::make_shared<bool>(false);
    std::uint64_t appliedRevision{};
    int step{},ticks{};
};
}
int main(int argc,char** argv) try {
    if(argc!=3) return 2;
    juce::ScopedJuceInitialiser_GUI init;
    const juce::File source(juce::String::fromUTF8(argv[1])), out(juce::String::fromUTF8(argv[2]));
    if(!out.isDirectory() || out.getNumberOfChildFiles(juce::File::findFilesAndDirectories)!=0) return 2;
    desktop::draftUI::DraftComparisonFixture fixture(source,out);
    juce::MessageManager::getInstance()->runDispatchLoop();
    return fixture.code;
} catch(const std::exception& e) {
    std::cerr<<"FAIL "<<e.what()<<std::endl;
    return 1;
}
