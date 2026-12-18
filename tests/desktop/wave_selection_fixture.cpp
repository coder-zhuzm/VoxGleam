// Standalone JUCE fixture. Pass a fresh empty directory, no user WAVs or devices.
#define VOXGLEAM_PROJECT_OPEN_FIXTURE 1
#include "apps/desktop/session.hpp"
#undef START_JUCE_APPLICATION
#define START_JUCE_APPLICATION(AppClass)
#include "apps/desktop/main.cpp"

namespace desktop {
struct ProjectOpenFixture {
    explicit ProjectOpenFixture(const File& dir)
        : file(dir.getChildFile("synthetic.wav")), projectFile(dir.getChildFile("wave.vgproject")) {
        check(dir.isDirectory() && fs::is_empty(nativePath(dir)), "need an empty test directory");
        api::detail::write_wav(nativePath(file),rate,std::vector<float>(180*rate,0.01f));
        revision=api::inspectWav(nativePath(file)).revision;
    }

    void run() {
        Workbench reopened;
        DocumentWindow window("Waveform selection fixture",Colours::black,0);
        window.setContentNonOwned(&work,false);
        window.setBounds(50,50,1090,640);
        window.setVisible(true);
        work.load(file);
        waitFor([&]{ return work.source && !work.interactionsLocked(); },"180s WAV did not load");
        exercise();
        check(work.saveProjectTo(projectFile),"save failed");
        waitFor([&]{ return !work.interactionsLocked() && projectFile.existsAsFile(); },"project save failed");
        check(project::read(projectFile).range==api::SampleRange{52*rate+17,128*rate-17},
              "saved exact project frames");
        // A fresh Workbench actually reopens the manifest, rather than
        // interpreting the already-open-project fast path as a restore.
        window.setContentNonOwned(&reopened,false);
        reopened.restoreProject(projectFile);
        waitFor([&]{ return reopened.source && !reopened.interactionsLocked(); },"project reopen failed");
        const Wave::Range expected{52*rate+17,180*rate};
        check(Wave::Range{reopened.start,reopened.end}==expected && reopened.wave.displayedRange()==expected,
              "reopened project lost exact range frames");
        check(api::inspectWav(nativePath(file)).revision==revision && !work.output.opened() && !reopened.output.opened(),
              "source revision or output changed");
        window.clearContentComponent();
        std::cout<<"PASS 180s WAV: edges, move, clamp, preview, seek, release, cancel, lock, project\n";
    }
private:
    static void check(bool ok,const char* why) { if (!ok) throw std::runtime_error(why); }
    template<typename F> static void waitFor(F ready,const char* why) {
        const auto until=Time::getMillisecondCounterHiRes()+15000.;
        while(!ready() && Time::getMillisecondCounterHiRes()<until)
            MessageManager::getInstance()->runDispatchLoopUntil(10);
        check(ready(),why);
    }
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
    void drag(int from,int to,Wave::Range wanted,bool shift=false,
              const char* why="preview includes clamp; timer never commits the edit") {
        auto& wave=work.wave;
        const Wave::Range old{work.start,work.end};
        wave.mouseDown(event(from,from,shift));
        wave.mouseDrag(event(from,to,shift));
        work.timerCallback();
        check(wave.displayedRange()==wanted && old==Wave::Range{work.start,work.end},
              why);
        wave.mouseUp(event(from,to,shift));
        exact(wanted,"release must match visible range");
    }
    void offsetGrip() {
        auto& wave=work.wave;
        const auto fixedFirst=20*rate+17; // retain subpixel source frames
        const auto originalEnd=80*rate;
        const auto pixel=rate/5;
        work.changeRange(fixedFirst,originalEnd);
        drag(396,397,{fixedFirst,originalEnd+pixel},false,
             "right grip moved against a one-pixel drag from inside the handle");
        drag(405,404,{fixedFirst,originalEnd}); // grab outside the updated right edge
        drag(104,103,{fixedFirst-pixel,originalEnd}); // left grip, grab inside
        drag(95,96,{fixedFirst,originalEnd}); // left grip, grab outside
        wave.mouseDown(event(396,396));
        wave.mouseUp(event(396,396));
        exact({fixedFirst,originalEnd},"handle click jumped without a drag");

        work.changeRange(2*rate,60*rate);
        drag(6,-30,{0,60*rate}); // grip offset cannot block reaching file start
        work.changeRange(30*rate,178*rate);
        drag(894,940,{30*rate,180*rate}); // or file end
        work.changeRange(25*rate,55*rate);
        drag(129,500,{55*rate-rate/2,55*rate});
        work.changeRange(25*rate,55*rate);
        drag(271,80,{25*rate,25*rate+rate/2});

        // Exercise real Workbench transport state and callback processing,
        // using only in-memory audio. No device is opened or enumerated.
        work.changeRange(fixedFirst,originalEnd);
        std::array<float,32> samples{},rendered{};
        auto& player=work.output.player;
        const voxgleam::playback::Clip clip{samples.data(),samples.size()};
        check(player.prepare(&clip,1,rate),"synthetic playback prepare failed");
        player.setPlaying(true);
        wave.mouseDown(event(396,396));
        wave.mouseDrag(event(396,397));
        float* channels[]={rendered.data()};
        player.render(channels,1,8);
        work.timerCallback();
        check(player.isPlaying() && player.position()==8 &&
              Wave::Range{work.start,work.end}==Wave::Range{fixedFirst,originalEnd} &&
              wave.displayedRange()==Wave::Range{fixedFirst,originalEnd+pixel},
              "playback refresh lost a live >45-second drag or committed it early");
        wave.mouseUp(event(396,398)); // macOS may coalesce the final move
        exact({fixedFirst,originalEnd+2*pixel},"release disagreed with the final grip delta");
        check(!player.isPlaying() && !work.output.opened(),"editing must invalidate playback on commit");
        work.changeRange(0,180*rate,false);
        std::cout<<"PASS off-center grips, stationary frames, min/file clamps, click and synthetic playback during drag\n";
    }
    void exercise() {
        auto& wave=work.wave;
        wave.setBounds(0,0,916,192);
        exact({0,180*rate},"full 180s default");
        offsetGrip();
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
        drag(405,400,{51*rate+17,80*rate-39}); // preserve both off-grid frames instead of snapping the active edge
        drag(330,335,{52*rate+17,81*rate-39});
        drag(405,900,{52*rate+17,180*rate});
    }
    const File file,projectFile;
    api::SourceRevision revision;
    Workbench work;
};
}
int main(int argc,char** argv) try {
    if (argc!=2) return 2;
    juce::ScopedJuceInitialiser_GUI gui;
    desktop::ProjectOpenFixture fixture(juce::File::getCurrentWorkingDirectory().getChildFile(argv[1]));
    fixture.run();
    return 0;
} catch (const std::exception& ex) {
    std::cerr<<"FAIL "<<ex.what()<<std::endl;
    return 1;
}
