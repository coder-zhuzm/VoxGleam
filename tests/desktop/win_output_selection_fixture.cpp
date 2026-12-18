// Real JUCE Workbench/ComboBox/Play handlers, two deterministic synthetic endpoints.
// Never constructs a WASAPI output or opens hardware. On Windows, add
// -DVOXGLEAM_BUILD_WIN_OUTPUT_SELECTION_FIXTURE=ON to a desktop build, build
// target vg_win_selection, then run vg_win_selection.exe late and ... mismatch.
#define VOXGLEAM_PROJECT_OPEN_FIXTURE 1
#include "apps/desktop/output.hpp"
#if !JUCE_WINDOWS
#error Windows desktop fixture only
#endif
namespace desktop {
struct WinFixtureOutput {
    voxgleam::playback::AlignedPlayer player;
    String route;
    int opens{},closes{};
    void rescan(){close();}
    StringArray devices() const{return {"Built-in speakers","Headset"};}
    String backend() const{return "fixture";}
    bool opened() const{return route.isNotEmpty();}
    bool stale{};
    bool deviceListStale() const{return stale;}
    bool failed() const{return false;}
    void close(){if (opened()) ++closes; route.clear(); player.setPlaying(false);}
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
};
}
int main(int argc,char** argv){
    juce::ScopedJuceInitialiser_GUI juce;
    try {
        if(argc!=2 || (std::string_view(argv[1])!="late" && std::string_view(argv[1])!="mismatch")) return 2;
        desktop::ProjectOpenFixture::run(std::string_view(argv[1])=="mismatch");
        std::cout<<"PASS "<<argv[1]<<" Windows Workbench synthetic endpoints"<<std::endl;return 0;
    } catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<std::endl;return 1;}
}
