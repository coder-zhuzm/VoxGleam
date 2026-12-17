// Standalone JUCE fixture. Pass a fresh empty directory, no user WAVs or devices.
#define VOXGLEAM_PROJECT_OPEN_FIXTURE 1
#include "apps/desktop/session.hpp"
#undef START_JUCE_APPLICATION
#define START_JUCE_APPLICATION(AppClass)
#include "apps/desktop/main.cpp"

namespace desktop {
struct ProjectOpenFixture : private Timer {
    explicit ProjectOpenFixture(const File& dir)
        : file(dir.getChildFile("synthetic.wav")), projectFile(dir.getChildFile("wave.vgproject")) {
        check(dir.isDirectory() && fs::is_empty(nativePath(dir)), "need an empty test directory");
        api::detail::write_wav(nativePath(file),rate,std::vector<float>(180*rate,0.01f));
        revision=api::inspectWav(nativePath(file)).revision;
        work.load(file);
        startTimer(10);
    }
    int result=1;
private:
    static void check(bool ok,const char* why) { if (!ok) throw std::runtime_error(why); }
    static constexpr uint64_t rate=48000;
    static constexpr uint64_t limitSeconds=180;
    MouseEvent event(int down,int px,bool shift=false) {
        const auto now=Time::getCurrentTime();
        const int flags=ModifierKeys::leftButtonModifier | (shift ? ModifierKeys::shiftModifier : 0);
        return {Desktop::getInstance().getMainMouseSource(),{8.f+px,80.f},ModifierKeys(flags),
                1,0,0,0,0,&work.wave,&work.wave,now,{8.f+down,80.f},now,1,down!=px};
    }
    void exact(Wave::Range range,const char* why) {
        check(work.start==range.first && work.end==range.second && work.wave.displayedRange()==range,why);
    }
    // Coordinates are pixels after the graph inset; 5 px per second.
    void drag(int from,int to,Wave::Range wanted,bool shift=false) {
        auto& wave=work.wave;
        const Wave::Range old{work.start,work.end};
        wave.mouseDown(event(from,from,shift));
        wave.mouseDrag(event(from,to,shift));
        work.timerCallback();
        check(wave.displayedRange()==wanted && old==Wave::Range{work.start,work.end},
              "preview includes clamp; timer never commits the edit");
        wave.mouseUp(event(from,to,shift));
        exact(wanted,"release must match visible range");
    }
    void exercise() {
        auto& wave=work.wave;
        wave.setBounds(0,0,916,192);
        exact({0,180*rate},"full 180s default");
        drag(100,200,{20*rate,40*rate});
        drag(200,250,{20*rate,50*rate}); // right handle, not [40,50)
        drag(250,251,{20*rate,50*rate+rate/5});
        drag(251,400,{20*rate,80*rate});
        drag(400,250,{20*rate,50*rate});
        drag(100,150,{30*rate,50*rate});
        drag(200,450,{80*rate,100*rate});
        drag(450,935,{160*rate,180*rate}); // end clamp
        work.clipsReady=std::make_unique<ClipSet>();
        work.clipsReady->length=20*rate;
        wave.mouseDown(event(900,900)); wave.mouseUp(event(900,900));
        check(work.pendingSeek==20*rate-1,"seek to final playable frame");
        drag(850,-5,{0,20*rate});
        drag(100,101,{0,20*rate+rate/5}); // one-pixel resize
        drag(900,-20,{(180-limitSeconds)*rate,180*rate},true);
        drag(0,920,{0,limitSeconds*rate},true);
        wave.mouseDown(event(255,255,true));
        wave.mouseDrag(event(255,305,true));
        wave.mouseUp(event(255,405,true));
        exact({51*rate,81*rate},"release after coalesced mouse events");
        wave.mouseDown(event(405,405)); wave.mouseDrag(event(405,380));
        check(wave.keyPressed(KeyPress(KeyPress::escapeKey)),"Escape accepted");
        wave.mouseUp(event(405,380));
        exact({51*rate,81*rate},"Escape preserved range");
        wave.mouseDown(event(405,405)); wave.mouseDrag(event(405,375));
        work.busy=true; work.update(); work.busy=false; work.update();
        wave.mouseUp(event(405,375));
        exact({51*rate,81*rate},"late release after lock ignored");
        work.changeRange(51*rate+17,81*rate-39);
        drag(405,400,{51*rate+17,80*rate}); // preserve off-grid first frame
        drag(330,335,{52*rate+17,81*rate});
        drag(405,900,{52*rate+17,180*rate});
    }
    void timerCallback() override {
        try {
            check(++ticks<1500,"worker timeout");
            if (work.interactionsLocked()) return;
            switch (step++) {
            case 0:
                check(work.source.has_value(),"scan failed");
                exercise();
                check(work.saveProjectTo(projectFile),"save failed");
                return;
            case 1:
                check(project::read(projectFile).range==api::SampleRange{52*rate+17,128*rate-17},
                      "saved exact project frames");
                work.restoreProject(projectFile);
                return;
            case 2:
                exact({52*rate+17,180*rate},"same project reopened");
                check(api::inspectWav(nativePath(file)).revision==revision && !work.output.opened(),
                      "source revision or output changed");
                std::cout<<"PASS 180s WAV: edges, move, clamp, preview, seek, release, cancel, lock, project\n";
                result=0;
                break;
            }
        } catch (const std::exception& ex) { std::cerr<<"FAIL "<<ex.what()<<std::endl; }
        stopTimer(); MessageManager::getInstance()->stopDispatchLoop();
    }
    const File file,projectFile;
    api::SourceRevision revision;
    Workbench work;
    int step{},ticks{};
};
}
int main(int argc,char** argv) try {
    if (argc!=2) return 2;
    juce::ScopedJuceInitialiser_GUI gui;
    desktop::ProjectOpenFixture fixture(juce::File::getCurrentWorkingDirectory().getChildFile(argv[1]));
    juce::MessageManager::getInstance()->runDispatchLoop();
    return fixture.result;
} catch (const std::exception& ex) {
    std::cerr<<"FAIL "<<ex.what()<<std::endl;
    return 2;
}
