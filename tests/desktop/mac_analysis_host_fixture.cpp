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
        if (active || stale || reject || (id!=itemId(0) && id!=itemId(1)) || !clips) return "reject";
        std::array<voxgleam::playback::Clip,4> lanes{};
        if (clips->count < 1 || clips->count > 4) return "malformed fixture";
        for (int lane=0; lane<clips->count; ++lane)
            lanes[lane]={clips->at(lane),static_cast<size_t>(clips->length)};
        if (!player.prepare(lanes.data(),static_cast<size_t>(clips->count),clips->rate)) return "malformed fixture";
        active=true;
        return {};
    }
};
}
#include "apps/desktop/main.cpp"

namespace desktop {
struct ProjectOpenFixture {
    static void pendingSwitch() {
        const auto check=[](bool ok,const char* message) { if (!ok) throw std::runtime_error(message); };
        Workbench work;
        auto clips=std::make_shared<ClipSet>();
        clips->rate=48000; clips->count=1; clips->length=2048;
        clips->lanes[0].setSize(1,clips->length);
        juce::FloatVectorOperations::fill(clips->lanes[0].getWritePointer(0),0.125f,clips->length);
        work.clipsReady=clips; work.enumerate(); work.update();
        auto& out=work.output;
        const int a=out.itemId(0), b=out.itemId(1);
        int notices=0;
        auto original=work.devices.onChange;
        work.devices.onChange=[&] { ++notices; original(); };
        auto drain=[&](int before) {
            for(int i=0;i<100 && notices==before;++i)
                juce::MessageManager::getInstance()->runDispatchLoopUntil(10);
            check(notices>before,"asynchronous selection never delivered");
        };
        work.devices.setSelectedId(a,sendNotificationSync); work.play.onClick();
        check(out.opened() && out.last==a && out.player.isPlaying(),"first item was not playing");
        float block[64]{}; float* outChannels[]{block};
        out.player.render(outChannels,1,64); work.play.onClick();
        const auto frame=out.player.position();
        check(frame==64 && !out.player.isPlaying(),"paused position not set");
        int before=notices;
        work.devices.setSelectedId(b,sendNotificationAsync);
        check(notices==before && out.opens==1,"selection changed route before explicit Play");
        work.play.onClick();
        check(out.opens==2 && out.opened() && out.last==b && out.player.isPlaying(),
              "first explicit Play did not start newly selected Mac output");
        out.player.render(outChannels,1,1); // seek is acknowledged by the output callback
        check(out.player.position()==frame+1 && block[0]==0.125f,"route change restarted the audition from frame zero");
        drain(before);
        check(out.opened() && out.opens==2 && out.last==b && out.player.isPlaying(),
              "late selection notification tore down the right route");
        // Holding an unconfirmed close is not authorisation to open another unit.
        out.failClose=true; before=notices;
        work.devices.setSelectedId(a,sendNotificationAsync); work.play.onClick();
        check(work.macReleaseBlocked && out.opened() && !out.player.isPlaying() && out.opens==2,
              "replacement opened after unconfirmed close");
        drain(before);
        check(work.macReleaseBlocked && out.opens==2,"notification retried unconfirmed close");
        out.failClose=false; work.disconnectListen.onClick();
        check(!out.opened() && !work.macReleaseBlocked && out.opens==2,"disconnect reopened a route");
        work.enumerate();
        work.devices.setSelectedId(out.itemId(0),sendNotificationSync); work.play.onClick();
        before=notices;
        work.devices.setSelectedId(out.itemId(1),sendNotificationAsync); out.stale=true;
        work.play.onClick();
        check(!out.opened() && out.opens==3 && !work.devices.getSelectedId(),"lost endpoint silently rebound");
        drain(before);
        work.devices.onChange=std::move(original);
        std::puts("PASS newly selected Mac output starts on first explicit Play at paused frame; stale and unconfirmed close never hand off");
    }
    static void run() {
        pendingSwitch();
        Workbench work;
        work.setSize(880,490);
        const auto check=[](bool ok,const char* message) { if (!ok) throw std::runtime_error(message); };
        auto& out=work.output;
        auto clips=std::make_shared<ClipSet>();
        clips->rate=48000;
        clips->count=4;
        clips->length=8192;
        const std::array<float,4> levels{0.125f,-0.125f,0.25f,-0.25f};
        for (int i=0;i<4;++i) {
            clips->lanes[i].setSize(1,8192);
            std::fill_n(clips->lanes[i].getWritePointer(0),8192,levels[i]);
        }
        work.clipsReady=clips;
        work.update();
        check(!out.scans && !out.opens && !work.devices.isEnabled(),"automatic scan or open");
        check(work.devices.getHeight()>0 && !work.devices.getBounds().intersects(work.refresh.getBounds()),
              "output controls overlap");
        work.play.onClick();
        check(out.scans==1 && !out.opens && !work.devices.getSelectedId(),"play without choice opened a unit");
        const auto choose=[&] { work.devices.setSelectedId(out.itemId(1),sendNotificationSync); };
        // A ComboBox stores its ID immediately, but delivers onChange later.
        // Play while the real JUCE notification is still queued.
        int notices=0;
        auto onChoice=work.devices.onChange;
        work.devices.onChange=[&] { ++notices; onChoice(); };
        work.devices.setSelectedId(out.itemId(1),sendNotificationAsync);
        check(!notices && !out.opens,"selection alone opened audio");
        work.play.onClick();
        check(out.last==102 && out.opens==1 && out.opened() && out.player.isPlaying(),"wrong endpoint");
        for (int i=0; i<50 && !notices; ++i)
            juce::MessageManager::getInstance()->runDispatchLoopUntil(10);
        check(notices==1,"queued device selection was not delivered");
        check(out.last==102 && out.opens==1 && out.opened() && out.player.isPlaying(),
              "late selection notification disconnected the explicitly played route");
        work.devices.onChange=std::move(onChoice);
        std::puts("PASS delayed JUCE device selection preserves explicit Play on the same item ID");
        std::array<float,512> samples{};
        float* rendered[]={samples.data()};
        for (std::size_t lane=0;lane<4;++lane) {
            const auto before=out.player.position();
            check(work.buttons[lane].isEnabled(),"valid lane disabled");
            work.buttons[lane].onClick();
            check(work.selected==lane && out.player.position()==before && out.opens==1,
                  "lane click reset playhead or reopened output");
            out.player.render(rendered,1,samples.size());
            check(out.player.position()==before+samples.size() &&
                  std::abs(samples.back()-levels[lane])<1e-6f,"lane click did not change rendered PCM");
        }
        work.play.onClick();
        check(out.opened() && !out.player.isPlaying(),"pause discarded route");
        const auto pausedAt=out.player.position();
        work.buttons[1].onClick();
        out.player.render(rendered,1,samples.size());
        check(work.selected==1 && !out.player.isPlaying() && out.player.position()==pausedAt &&
              samples.back()==0.0f,"lane click during pause moved playhead or played audio");
        std::puts("PASS A-D button callbacks select distinct PCM without resetting the playhead; pause remains silent");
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
        work.devices.onChange(); // a late menu notice is not permission to retry a failed release
        check(out.opened() && work.macReleaseBlocked,"late device notification retried quarantined close");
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
