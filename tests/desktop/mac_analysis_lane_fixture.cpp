// Actual Workbench + manifest decoder + Mac lease; synthetic outputs only.
// Pass an empty temporary directory. No hardware or Mac AUHAL linkage.
#define VOXGLEAM_PROJECT_OPEN_FIXTURE 1
#define VOXGLEAM_SYNTHETIC_MAC_ANALYSIS 1
#include "apps/desktop/session.hpp"
#include "core/playback/mac_output_lease.hpp"
#include <algorithm>
#undef START_JUCE_APPLICATION
#define START_JUCE_APPLICATION(AppClass)
namespace desktop {
struct MacAnalysisOutput {
    using Lease=voxgleam::playback::mac_output::Lease;
    Lease lease;
    Lease::Token token{};
    voxgleam::playback::AlignedPlayer& player=lease.player;
    bool render(float* const* out,unsigned channels,unsigned frames) { return Lease::render(token,out,channels,frames); }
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
        if (!lease.retire()) return false;
        token=0;
        return true;
    }
    String open(int id,std::shared_ptr<const ClipSet> clips) {
        ++opens;
        last=id;
        if (reject || id!=itemId(1) || !clips) return "reject";
        using namespace voxgleam::rack::mac_endpoints;
        const Endpoint endpoint{"synth-only",11,"No unit",{},{2},Transport::builtIn,48000};
        token=lease.prepare(endpoint,Snapshot{true,{endpoint}},std::move(clips));
        if (!token) return "malformed fixture";
        active=true;
        return {};
    }
};
}
#include "apps/desktop/main.cpp"

namespace desktop {
struct ProjectOpenFixture {
    static void run(const File& root) {
        Workbench work;
        work.setSize(880,490);
        const auto check=[](bool ok,const char* message) { if (!ok) throw std::runtime_error(message); };
        auto& out=work.output;
        // Make four different canonical Float32 WAVs and go through the real
        // manifest/decoder, as in Workbench's asynchronous render delivery.
        check(root.isDirectory() && fs::is_empty(nativePath(root)),"fresh fixture folder");
        constexpr size_t length=4096, fade=384;
        const auto sample=[](size_t i,size_t frame) {
            return std::array{.125f,-.25f,.375f,-.5f}[i]+float(frame%16)*.001f;
        };
        auto manifest=api::detail::stream();
        manifest<<"{\"schemaVersion\":1,\"sampleRateHz\":48000,\"sampleCount\":"<<length<<",\"tracks\":[";
        for(size_t i=0;i<4;++i) {
            const auto label=std::string(1,static_cast<char>('A'+i));
            const auto name=label+".wav";
            if (i) manifest<<",";
            manifest<<"{\"label\":\""<<label<<"\",\"file\":\""<<name<<"\"}";
            std::vector<float> pcm(length);
            for(size_t n=0;n<pcm.size();++n) pcm[n]=sample(i,n);
            api::detail::write_wav(nativePath(root)/name,48000,pcm);
        }
        manifest<<"]}";
        api::detail::save(nativePath(root)/"levels.json",manifest.str());
        work.clipsReady=desktop::clips(root,{});
        check(work.clipsReady && work.clipsReady->count==4 && work.clipsReady->length==length,"decoded dimensions");
        for(size_t i=0;i<4;++i)
            check(work.clipsReady->at(static_cast<int>(i))[123]==sample(i,123),"distinct decoded WAVs");
        const std::weak_ptr<const ClipSet> clipLifetime=work.clipsReady;
        work.update();
        check(!out.scans && !out.opens && !work.devices.isEnabled(),"automatic scan or open");
        check(work.devices.getHeight()>0 && !work.devices.getBounds().intersects(work.refresh.getBounds()),
              "output controls overlap");
        work.play.onClick();
        check(out.scans==1 && !out.opens && !work.devices.getSelectedId(),"play without choice opened a unit");
        const auto choose=[&] { work.devices.setSelectedId(out.itemId(1),sendNotificationSync); };
        choose();
        check(!out.opens,"selection alone opened audio");
        work.buttons[2].onClick(); // preselect C before opening any output
        check(!out.opens && work.selected==2,"wrong selection or automatic open");
        work.play.onClick();
        check(out.last==102 && out.opens==1 && out.opened() && out.player.isPlaying(),"wrong endpoint");
        std::array<float,512> left{},right{};
        float* pcm[]{left.data(),right.data()};
        auto expectLane=[&](size_t previous,size_t next,bool crossfade) {
            const auto first=out.player.position();
            check(out.render(pcm,2,left.size()),"realtime lease rejected fake callback");
            check(out.player.position()==first+left.size() && left==right,"aligned stereo cursor");
            if (crossfade) {
                const auto blended=sample(previous,first)+(sample(next,first)-sample(previous,first))/fade;
                check(std::abs(left[0]-blended)<1e-6f,"selected switch did not start during this block");
            }
            for(size_t n=(crossfade ? fade-1 : 0);n<left.size();++n)
                check(left[n]==sample(next,first+n),"wrong steady PCM lane");
        };
        expectLane(0,2,true);
        work.buttons[1].onClick();
        check(work.buttons[1].getToggleState() && !work.buttons[2].getToggleState(),"incorrect active button");
        expectLane(2,1,true);
        work.buttons[3].onClick(); expectLane(1,3,true);
        work.buttons[0].onClick(); expectLane(3,0,true);
        work.play.onClick();
        check(out.opened() && !out.player.isPlaying(),"pause discarded route");
        work.buttons[2].onClick();
        const auto pos=out.player.position();
        check(out.render(pcm,2,left.size()) && out.player.position()==pos &&
              std::all_of(left.begin(),left.end(),[](float x){return x==0;}),"pause or selected paused emitted audio");
        work.play.onClick();
        expectLane(2,2,false);
        work.play.onClick();
        for (size_t i:{0u,1u,3u}) check(!work.buttons[i].getToggleState(),"stale button toggled");
        check(work.buttons[2].getToggleState() && work.selected==2,"paused lane not persisted");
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
        work.invalidate();
        check(clipLifetime.expired(),"lease retained clips after close and inval");
        std::puts("PASS decoded A–D all distinct; clicked C->B->D->A, callback entered new fade on first frame, steady on frame 384; paused preselect C resumes correctly, position maintained.");
        std::puts("PASS actual Workbench with synthetic Mac output: no startup scan, explicit ID (duplicate "
                  "labels), pause/stop/switch, loss, close failure blocks rack and quit, retry, no reopen.");
    }
};
}
int main(int argc,char** argv) try {
    if (argc!=2) return 2;
    juce::ScopedJuceInitialiser_GUI gui;
    desktop::ProjectOpenFixture::run(juce::File::getCurrentWorkingDirectory().getChildFile(argv[1]));
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr,"FAIL %s\n",e.what());
    return 1;
}
