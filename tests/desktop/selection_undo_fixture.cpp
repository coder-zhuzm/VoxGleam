// Synthetic stereo WAV, real Workbench waveform and JUCE button dispatch.
// Use a new empty directory. No audio device, customer recordings or live input.
#define VOXGLEAM_PROJECT_OPEN_FIXTURE 1
#include "apps/desktop/session.hpp"
#undef START_JUCE_APPLICATION
#define START_JUCE_APPLICATION(AppClass)
#include "apps/desktop/main.cpp"

namespace desktop {
struct ProjectOpenFixture {
    static void check(bool ok,const char* why) { if (!ok) throw std::runtime_error(why); }
    template<typename F> static void waitFor(F ready,const char* why) {
        const auto until=Time::getMillisecondCounterHiRes()+15000.;
        while (!ready() && Time::getMillisecondCounterHiRes()<until)
            MessageManager::getInstance()->runDispatchLoopUntil(10);
        check(ready(),why);
    }
    static void stereoFile(const File& file) {
        constexpr int rate=48000, bytes=rate*12*2*2;
        FileOutputStream s(file);
        check(s.openedOk(),"cannot create fixture");
        s.write("RIFF",4); s.writeInt(36+bytes); s.write("WAVEfmt ",8);
        s.writeInt(16); s.writeShort(1); s.writeShort(2); s.writeInt(rate);
        s.writeInt(4*rate); s.writeShort(4); s.writeShort(16);
        s.write("data",4); s.writeInt(bytes); s.writeRepeatedByte(0,bytes);
        s.flush(); check(s.getStatus().wasOk(),"cannot finish fixture");
    }
    static void run(const File& folder) {
        check(folder.isDirectory() && fs::is_empty(nativePath(folder)),"need a fresh empty test directory");
        const auto file=folder.getChildFile("synthetic-stereo.wav");
        stereoFile(file);
        MemoryBlock original;
        check(file.loadFileAsData(original),"cannot read new fixture");
        Workbench work;
        DocumentWindow window("Range undo fixture",Colours::black,0);
        window.setContentNonOwned(&work,false);
        window.setBounds(50,50,1090,640); window.setVisible(true);
        work.filesDropped({file.getFullPathName()},0,0);
        waitFor([&]{return work.source && !work.interactionsLocked();},"WAV drop did not load");
        auto undo=[&]() -> TextButton* {
            for (auto* c : work.getChildren())
                if (auto* b=dynamic_cast<TextButton*>(c); b && b->getButtonText()==tr("撤销选区")) return b;
            return nullptr;
        };
        check(undo()!=nullptr,"no undo control for a committed waveform selection");
        check(!undo()->isEnabled(),"undo enabled before a real edit");
        work.channel.setSelectedId(1,sendNotificationSync);
        constexpr uint64_t rate=48000;
        const Wave::Range previous{rate+17,7*rate-23};
        work.changeRange(previous.first,previous.second); // imported off-grid bounds as setup
        auto& wave=work.wave;
        const auto x=[&](double seconds){
            return 8+roundToInt((wave.getWidth()-16)*seconds/12.);
        };
        const auto event=[&](int origin,int at){
            const auto t=Time::getCurrentTime();
            return MouseEvent(Desktop::getInstance().getMainMouseSource(),{float(at),80.f},
                ModifierKeys(ModifierKeys::leftButtonModifier),1,0,0,0,0,&wave,&wave,t,
                {float(origin),80.f},t,1,origin!=at);
        };
        const auto dragRight=[&] {
            const auto from=x(double(work.end)/rate),to=x(9.);
            wave.mouseDown(event(from,from)); wave.mouseDrag(event(from,to)); wave.mouseUp(event(from,to));
            check(work.start==previous.first && work.end>8*rate,"right drag was not committed");
        };
        dragRight();
        check(undo()->isVisible() && undo()->isEnabled() && !undo()->getBounds().isEmpty() &&
              !undo()->getBounds().intersects(work.duration.getBounds()),"undo overlaps range readout");
        // A no-motion release isn't another edit and must leave history intact.
        const auto stationary=x(5.);
        wave.mouseDown(event(stationary,stationary)); wave.mouseUp(event(stationary,stationary));
        auto lanes=std::make_unique<ClipSet>();
        lanes->count=2; lanes->length=128; work.clipsReady=std::move(lanes); work.update();
        undo()->triggerClick();
        waitFor([&]{return !undo()->isEnabled();},"button did not consume single-step undo");
        check(work.start==previous.first && work.end==previous.second &&
              wave.displayedRange()==previous && !work.clipsReady &&
              !work.output.opened() && !work.output.player.isPlaying(),"undo lost exact frames or kept stale audition");
        dragRight();
        work.busy=true; work.update();
        check(!undo()->isEnabled(),"worker lock permits undo");
        work.busy=false; work.update();
        check(undo()->isEnabled(),"temporary lock dropped undo");
        const auto moved=wave.displayedRange();
        work.channel.setSelectedId(2,sendNotificationSync);
        check(!undo()->isEnabled() && wave.displayedRange()==moved,"undo leaked to other stereo channel");
        work.channel.setSelectedId(1,sendNotificationSync);
        check(!undo()->isEnabled(),"channel round trip revived history");
        work.changeRange(previous.first,previous.second);
        dragRight();
        const auto second=folder.getChildFile("other.wav");
        stereoFile(second); work.load(second);
        waitFor([&]{return work.source && !work.interactionsLocked();},"replacement WAV did not load");
        work.channel.setSelectedId(1,sendNotificationSync);
        check(!undo()->isEnabled(),"undo leaked across source replacement");
        MemoryBlock after;
        check(file.loadFileAsData(after) && after==original,"original WAV bytes changed");
        window.clearContentComponent();
        std::puts("PASS Workbench: WAV drop, actual drag/release, button undo to exact frames, single-step, no stale audition, lock, channel, replacement, WAV unchanged");
    }
};
}
int main(int argc,char** argv) try {
    if (argc!=2) return 2;
    juce::ScopedJuceInitialiser_GUI gui;
    desktop::ProjectOpenFixture::run(juce::File::getCurrentWorkingDirectory().getChildFile(argv[1]));
    return 0;
} catch (const std::exception& ex) { std::cerr<<"FAIL "<<ex.what()<<std::endl; return 1; }
