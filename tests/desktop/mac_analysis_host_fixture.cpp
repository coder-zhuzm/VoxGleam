// Actual Workbench UI with a synthetic, deterministic output instead of
// any audio device APIs. This fixture never links the AUHAL implementation.
#define VOXGLEAM_PROJECT_OPEN_FIXTURE 1
#define VOXGLEAM_SYNTHETIC_MAC_ANALYSIS 1
#include "apps/desktop/session.hpp"
#include "core/playback/aligned_player.hpp"
#undef START_JUCE_APPLICATION
#define START_JUCE_APPLICATION(AppClass)
namespace desktop {
struct MacAnalysisOutput {
    voxgleam::playback::AlignedPlayer player;
    int scans{},opens{},last{};
    bool active{},failClose{},stale{},reject{};
    void rescan() { ++scans; stale=false; }
    StringArray devices() const { return {"Speaker","Speaker"}; }
    int itemId(int i) const { return 100*scans+i+1; }
    String backend() const { return "Fixture"; }
    bool opened() const { return active; }
    bool failed() const { return stale; }
    bool deviceListStale() const { return stale; }
    bool close() {
        player.setPlaying(false);
        if (active && failClose) return false;
        active=false;
        return true;
    }
    String open(int id,std::shared_ptr<const ClipSet> clips) {
        ++opens;
        last=id;
        if (reject || id!=itemId(1) || !clips) return "reject";
        const voxgleam::playback::Clip source{clips->at(0),static_cast<size_t>(clips->length)};
        if (!player.prepare(&source,1,48000)) return "malformed fixture";
        active=true;
        return {};
    }
};
}
#include "apps/desktop/main.cpp"

namespace desktop {
struct ProjectOpenFixture {
    static void run() {
        Workbench work;
        work.setSize(880,490);
        const auto check=[](bool ok,const char* message) { if (!ok) throw std::runtime_error(message); };
        auto& out=work.output;
        auto clips=std::make_shared<ClipSet>();
        clips->rate=48000;
        clips->count=2;
        clips->length=128;
        for (int i=0;i<2;++i) { clips->lanes[i].setSize(1,128); clips->lanes[i].clear(); }
        work.clipsReady=clips;
        work.update();
        check(!out.scans && !out.opens && !work.devices.isEnabled(),"automatic scan or open");
        check(work.devices.getHeight()>0 && !work.devices.getBounds().intersects(work.refresh.getBounds()),
              "output controls overlap");
        work.play.onClick();
        check(out.scans==1 && !out.opens && !work.devices.getSelectedId(),"play without choice opened a unit");
        const auto choose=[&] { work.devices.setSelectedId(out.itemId(1),sendNotificationSync); };
        choose();
        check(!out.opens,"selection alone opened audio");
        work.play.onClick();
        check(out.last==102 && out.opens==1 && out.opened() && out.player.isPlaying(),"wrong endpoint");
        work.play.onClick();
        check(out.opened() && !out.player.isPlaying(),"pause discarded route");
        work.devices.setSelectedId(out.itemId(0),sendNotificationSync);
        check(!out.opened() && out.opens==1,"switch automatically opened another device");
        choose();
        work.play.onClick();
        work.stop.onClick();
        check(!out.opened() && !work.pendingSeek,"reset did not close");
        work.play.onClick();
        out.stale=true;
        work.timerCallback();
        check(!out.opened() && !work.devices.getNumItems() && out.opens==3,"loss triggered fallback");
        work.refresh.onClick();
        check(!work.devices.getSelectedId(),"refresh chose a default");
        choose();
        out.reject=true;
        work.play.onClick();
        check(!out.opened() && !work.devices.getNumItems(),"failed open retained route");
        out.reject=false;
        work.refresh.onClick();
        choose();
        work.play.onClick();
        out.failClose=true;
        work.showRack(true);
        check(out.opened() && !work.rackVisible && !work.play.isEnabled() &&
              work.disconnectListen.isEnabled() && work.disconnectListen.isVisible() &&
              work.macReleaseBlocked,"unconfirmed close navigated or hid retry");
        work.requestWorkbenchQuit();
        check(work.macReleaseBlocked && !work.quitAttempt && out.opened(),"quit ignored held route");
        const auto called=out.opens;
        out.failClose=false;
        work.timerCallback();
        check(out.opened(),"timer retried pending release without user intent");
        work.disconnectListen.onClick();
        check(!out.opened() && !work.macReleaseBlocked && out.opens==called,"retry failed or reopened");
        work.refresh.onClick(); choose(); work.play.onClick();
        work.showRack(true);
        check(work.rackVisible && !out.opened() && !work.devices.getSelectedId(),"rack inherited output");
        work.showRack(false);
        check(!work.rackVisible && !out.opened() && out.opens==called+1,"return auto-reopened");
        std::puts("PASS actual Workbench with synthetic Mac output: no startup scan, explicit ID (duplicate "
                  "labels), pause/stop/switch, loss, close failure blocks rack and quit, retry, no reopen.");
    }
};
}
int main() try {
    juce::ScopedJuceInitialiser_GUI gui;
    desktop::ProjectOpenFixture::run();
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr,"FAIL %s\n",e.what());
    return 1;
}
