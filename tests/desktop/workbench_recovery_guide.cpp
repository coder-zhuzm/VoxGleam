// Configure the desktop with -DBUILD_TESTING=ON -DVOXGLEAM_BUILD_WORKBENCH_RECOVERY_FIXTURE=ON.
// Build vg_workbench_recovery_guide, then ctest -R vg_workbench_recovery_guide_window in a macOS GUI session.
// Exercise the actual desktop window and navigation; no recorder or sound device.
#define VOXGLEAM_PROJECT_OPEN_FIXTURE 1
#include "apps/desktop/session.hpp"
#undef START_JUCE_APPLICATION
#define START_JUCE_APPLICATION(AppClass)
#include "apps/desktop/main.cpp"

namespace desktop {
struct ProjectOpenFixture {
    static void check(bool condition, const char* note) {
        if (!condition) throw std::runtime_error(note);
    }
    static void click(juce::Button& b) {
        check(b.isShowing() && b.isEnabled(),"cannot interact with the mounted control");
        b.triggerClick();
        MessageManager::getInstance()->runDispatchLoopUntil(200);
    }
    static void run() {
        MainWindow window;
        auto& work=window.workbench();
        auto* entry=dynamic_cast<TextButton*>(work.findChildWithID("analysis.takeRecovery"));
        auto* panel=work.findChildWithID("analysis.takeRecovery.panel");
        check(entry && panel && !panel->isShowing(),"real Analysis entry missing or open by default");
        auto* guide=dynamic_cast<TextEditor*>(panel->findChildWithID("analysis.takeRecovery.instructions"));
        auto* stage=dynamic_cast<TextButton*>(panel->findChildWithID("recovery.pickStage"));
        auto* destination=dynamic_cast<TextButton*>(panel->findChildWithID("recovery.pickOutputParent"));
        auto* command=dynamic_cast<TextButton*>(panel->findChildWithID("recovery.copyCommand"));
        check(guide && stage && destination && command,"mounted panel missing the recovery controls");
        check(!entry->getBounds().isEmpty() && !entry->getBounds().intersects(work.suggestionButton.getBounds()),"overlapping buttons");
        for (const auto size : {juce::Point<int>{1150,700},juce::Point<int>{880,490}}) {
            window.setSize(size.x,size.y);
            check(entry->getWidth()>=88 && entry->getHeight()>=22 && guide->getHeight()>=34 &&
                  stage->getHeight()>=22 && destination->getHeight()>=22 &&
                  entry->getBounds().getIntersection(panel->getBounds()).isEmpty(),"insufficient usable space");
        }
        click(*entry);
        // JUCE triggerClick dispatches asynchronously; capture diagnostics before asserting.
        const auto until=Time::getMillisecondCounterHiRes()+3000.0;
        while (!guide->isShowing() && Time::getMillisecondCounterHiRes()<until)
            MessageManager::getInstance()->runDispatchLoopUntil(10);
        auto text=guide->getText();
        std::cerr<<"navigation: showing="<<guide->isShowing()<<" readOnly="<<guide->isReadOnly()
            <<" diagVisible="<<work.diag.isShowing()<<" enabled="<<entry->isEnabled()
            <<" open="<<work.recoveryGuideOpen<<" offline="<<work.offlineQuitScope()
            <<" locked="<<work.interactionsLocked()<<" text=["<<text<<"]"<<std::endl;
        check(guide->isShowing() && guide->isReadOnly() && !work.diag.isShowing() &&
              text.contains(tr("尚未校验")) && text.contains("-B scripts/recording/recover_take.py guided") &&
              text.contains("EXPORT"),"missing read-only recovery handoff");
        check(stage->isShowing() && stage->isEnabled() && command->isShowing() && command->isEnabled() &&
              destination->isShowing() && !destination->isEnabled(),"selection or fixed command not available in the right order");
        guide->moveCaretToEnd(false);
        check(guide->getCaretPosition()==text.length(),"guide ending inaccessible");
        click(*entry); check(!guide->isShowing() && work.diag.isShowing(),"did not return to diagnosis");
        click(*entry); click(work.rackTab);
        check(!entry->isShowing() && !guide->isShowing() && work.rackVisible,"entry leaked into Rack");
        click(work.tab);
        check(entry->isShowing() && !guide->isShowing() && work.diag.isShowing(),"stale guide after returning");
        click(*entry); work.busy=true; work.update();
        check(!entry->isEnabled() && !guide->isShowing(),"guide survived busy transition");
        work.busy=false; work.update();
        check(!work.source && !work.output.opened() && entry->isEnabled(),"guide changed source/output or failed to unlock");
        std::puts("PASS actual MainWindow > Analysis > recovery handoff; selection controls, fixed command, close, rack round-trip, busy gate, no source or audio opened");
    }
};
}
int main() try {
    juce::ScopedJuceInitialiser_GUI gui;
    desktop::ProjectOpenFixture::run();
    return 0;
} catch(const std::exception& e) { std::cerr << "FAIL " << e.what() << std::endl; return 1; }
