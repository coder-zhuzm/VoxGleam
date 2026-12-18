// Real JUCE Workbench/ComboBox/Play handlers, two deterministic synthetic endpoints.
// Never constructs a WASAPI output or opens hardware. On Windows, add
// -DVOXGLEAM_BUILD_WIN_OUTPUT_SELECTION_FIXTURE=ON to a desktop build, build
// target vg_win_selection and run it with late, mismatch, stale, or failed.
#define VOXGLEAM_PROJECT_OPEN_FIXTURE 1
#include "apps/desktop/output.hpp"
#if !JUCE_WINDOWS
#error Windows desktop fixture only
#endif
namespace desktop {
struct WinFixtureOutput {
    voxgleam::playback::AlignedPlayer player;
    String route;
    int opens{},closes{},scans{};
    void rescan(){close(); ++scans; stale=false;}
    StringArray devices() const{return stale ? StringArray{} : StringArray{"Built-in speakers","Headset"};}
    String backend() const{return "fixture";}
    bool opened() const{return route.isNotEmpty();}
    bool stale{},fault{};
    bool deviceListStale() const{return stale;}
    bool failed() const{return stale || fault;}
    void close(){if (opened()) ++closes; route.clear(); player.setPlaying(false); fault=false;}
    String open(const String& s,const ClipSet& c){
        close(); voxgleam::playback::Clip track{c.at(0),size_t(c.length)};
        if (stale || !devices().contains(s) || !player.prepare(&track,1,48000)) return "fixture refused open";
        ++opens;route=s;return {};
    }
};
}
#undef START_JUCE_APPLICATION
#define START_JUCE_APPLICATION(AppClass)
#define Output WinFixtureOutput
#include "apps/desktop/main.cpp"
#undef Output

namespace voxgleam::rack {
Inventory readEndpointInventory(std::stop_token) noexcept { std::abort(); }
}

namespace desktop {
struct ProjectOpenFixture {
    static void check(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
    static void run(bool mismatch){
        Workbench w;
        DocumentWindow window("Output selection fixture",Colours::black,0);
        window.setContentNonOwned(&w,false);window.setBounds(20,20,1000,640);window.setVisible(true);
        auto c=std::make_unique<ClipSet>();
        c->count=1;c->length=96;c->rate=48000;c->lanes[0].setSize(1,96);c->lanes[0].clear();
        w.clipsReady=std::move(c);
        w.enumerate();w.update();
        auto orig=w.devices.onChange; int callbacks=0;
        w.devices.onChange=[&]{++callbacks;orig();};
        auto pump=[&](int before){
            for(int i=0;i<100 && callbacks==before;++i) MessageManager::getInstance()->runDispatchLoopUntil(10);
            check(callbacks>before,"selection notification did not arrive");
        };
        auto play=[&]{check(w.play.isEnabled(),"Play disabled");w.play.onClick();};
        if(!mismatch){
            int before=callbacks;
            w.devices.setSelectedId(2,sendNotificationAsync);
            check(callbacks==before,"selection unexpectedly synchronous");play();
            check(w.output.route=="Headset" && w.output.player.isPlaying(),"explicit Play did not start headset");
            pump(before);
            check(w.output.route=="Headset" && w.output.player.isPlaying() && w.output.opens==1 && !w.output.closes,"late notification closed current headset");
        } else {
            w.devices.setSelectedId(1,sendNotificationSync);
            check(!w.output.opened(),"selection started output");play();play();
            check(w.output.route=="Built-in speakers" && !w.output.player.isPlaying(),"setup did not pause old speaker");
            int before=callbacks;w.devices.setSelectedId(2,sendNotificationAsync);
            check(callbacks==before,"selection unexpectedly synchronous");play();
            check(w.output.route=="Headset" && w.output.player.isPlaying() && w.output.opens==2 && w.output.closes==1,"Play reused old speaker before change notification");
            pump(before);check(w.output.route=="Headset" && w.output.player.isPlaying() && w.output.opens==2,"late notification interrupted explicit switch");
            w.devices.setSelectedId(0,sendNotificationSync);
            check(!w.output.opened() && w.output.opens==2,"clearing selection opened default or kept headset");
            w.devices.setSelectedId(1,sendNotificationSync);w.output.stale=true;play();
            check(!w.output.opened() && w.output.opens==2 && w.devices.getSelectedId()==0,"stale list silently retried/opened a device");
        }
        w.devices.onChange=orig;window.clearContentComponent();
    }
    static void invalidatedBeforeTimer(bool staleList){
        Workbench w;
        DocumentWindow window("Output invalidation fixture",Colours::black,0);
        window.setContentNonOwned(&w,false);window.setBounds(20,20,1000,640);window.setVisible(true);
        auto c=std::make_unique<ClipSet>();
        c->count=1;c->length=96;c->rate=48000;c->lanes[0].setSize(1,96);c->lanes[0].clear();
        w.clipsReady=std::move(c);
        w.enumerate();
        const auto play=[&]{check(w.play.isEnabled(),"Play disabled"); w.play.onClick();};
        w.devices.setSelectedId(1,sendNotificationSync);
        play(); play();
        check(!w.output.player.isPlaying() && w.output.route=="Built-in speakers","healthy pause lost speaker route");
        play();
        check(w.output.player.isPlaying() && w.output.opens==1 && w.output.closes==0,
              "healthy resume failed to reuse the exact selected speaker");
        play();
        w.timerCallback(); // Stable paused display before the backend notification.
        check(w.play.getButtonText()==tr("播放"),"fixture did not establish a paused display");

        w.output.stale=staleList; w.output.fault=!staleList;
        // Invoke the production Play handler before pumping any message or timer.
        play();
        check(!w.output.player.isPlaying(),staleList ?
              "stale route resumed before the timer" : "failed route resumed before the timer");
        check(!w.output.opened() && w.output.opens==1 && w.output.closes==1 && w.output.scans==1,
              "refused Play did not close once, attempted a replacement or scanned automatically");
        check(w.winOpenedItem==0 && w.devices.getSelectedId()==0 && w.play.getButtonText()==tr("播放"),
              "refused Play left stale selection or playback state visible");
        check(w.devices.getNumItems()==(staleList?0:2),"stale rows were retained or current rows lost");
        check(w.status.getText()==(staleList ? tr("输出列表已变化。请刷新并手动选择。")
                                            : tr("输出已断开。请刷新并手动选择设备。")),
              "refused Play did not give the corresponding manual retry instruction");
        w.timerCallback();
        check(w.output.closes==1 && w.output.scans==1 && !w.output.player.isPlaying(),
              "the later timer retried a refused playback");

        w.refresh.onClick();
        check(!w.output.failed() && w.output.scans==2 && w.output.opens==1 &&
              w.devices.getSelectedId()==0 && !w.output.opened(),"manual refresh chose or opened a default");
        w.devices.setSelectedId(2,sendNotificationSync);
        check(!w.output.opened(),"manual reselection started playback");
        play();
        check(w.output.route=="Headset" && w.output.opens==2 && w.output.player.isPlaying(),
              "explicit retry did not use the chosen headset");
        window.clearContentComponent();
    }
};
}
int main(int argc,char** argv){
    juce::ScopedJuceInitialiser_GUI juce;
    try {
        if(argc!=2) return 2;
        const std::string_view mode(argv[1]);
        using F=desktop::ProjectOpenFixture;
        if (mode=="late") F::run(false);
        else if (mode=="mismatch") { F::run(true); F::invalidatedBeforeTimer(true); F::invalidatedBeforeTimer(false); }
        else if (mode=="stale" || mode=="failed") F::invalidatedBeforeTimer(mode=="stale");
        else return 2;
        std::cout<<"PASS "<<argv[1]<<" Windows Workbench synthetic endpoints"<<std::endl;return 0;
    } catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<std::endl;return 1;}
}
