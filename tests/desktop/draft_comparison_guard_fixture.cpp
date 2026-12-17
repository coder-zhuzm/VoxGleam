// Synthetic local Workbench: no native outputs, no real file chooser, no devices.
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
            case 0:
                if(!pane.isShowing()) return;
                stage(R"({"schemaVersion":1,"params":{"hpfHz":75}})");
                apply();
                pane.updateButtons();
                expect(pane.render_.isEnabled(),"applied draft eligible");
                appliedRevision=pane.draft_.editor().revision;
                pane.render(directory);
                expect(pane.busy_,"first real render started");
                ++step; return;
            case 1:
                if(pane.busy_) return;
                expect(pane.receipt_ && pane.receipt_->revision()==appliedRevision,"first render receipt");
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
                apply();
                pane.updateButtons();
                expect(pane.render_.isEnabled() && !pane.reveal_.isEnabled() &&
                       pane.draft_.editor().params.hpfHz==100,"only explicit application allows new comparison");
                pane.render(directory);
                expect(pane.busy_,"new applied render started");
                ++step; return;
            case 2:
                if(pane.busy_) return;
                expect(pane.receipt_ && pane.receipt_->revision()!=appliedRevision &&
                       pane.receipt_->revision()==pane.draft_.editor().revision &&
                       directory.getNumberOfChildFiles(File::findDirectories)==2,
                       "only newly applied revision rendered");
                std::cout<<"PASS first and second applied comparisons; guarded pending preview keeps old output inaccessible\n";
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
    File directory;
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
