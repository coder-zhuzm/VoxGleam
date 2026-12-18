// One production-generated blind session through real Workbench buttons and
// the common player on each platform. Only the OS output endpoint is replaced.
// No audio devices, user WAVs, microphone, network, or release artifacts.
#define VOXGLEAM_PROJECT_OPEN_FIXTURE 1
#include "apps/desktop/output.hpp"
#include <bit>
#include <cmath>
#include <cstdlib>
#include <limits>
#if JUCE_MAC
#define VOXGLEAM_SYNTHETIC_MAC_ANALYSIS 1
#include "core/playback/mac_output_lease.hpp"
#elif !JUCE_WINDOWS
#error This fixture needs a native Mac or Windows Workbench
#endif

namespace desktop {
struct GeneratedFixtureOutput {
#if JUCE_MAC
    using Lease=voxgleam::playback::mac_output::Lease;
    Lease lease;
    Lease::Token token{};
    voxgleam::playback::AlignedPlayer& player=lease.player;
#else
    voxgleam::playback::AlignedPlayer player;
#endif
    int opens{},scans{};
    bool active{};
    void rescan() { close(); ++scans; }
    StringArray devices() const { return {"Test output"}; }
    int itemId(int i) const { return i==0 && scans>0 ? 100*scans+1:0; }
    String backend() const { return "In-memory test endpoint"; }
    bool opened() const { return active; }
    bool deviceListStale() const { return false; }
    bool failed() const { return false; }
    bool close() {
        player.setPlaying(false);
#if JUCE_MAC
        if (!lease.retire()) return false;
        token=0;
#endif
        active=false;
        return true;
    }
#if JUCE_MAC
    String open(int id,std::shared_ptr<const ClipSet> clips) {
        if (active || id<=0 || id!=itemId(0) || !clips ||
            (clips->rate!=44100 && clips->rate!=48000)) return "Unexpected fake Mac selection";
        using namespace voxgleam::rack::mac_endpoints;
        const Endpoint endpoint{"test-only",11,"No OS device",{},{2},Transport::builtIn,
                                static_cast<unsigned>(clips->rate)};
        token=lease.prepare(endpoint,Snapshot{true,{endpoint}},std::move(clips));
        if (!token) return "Generated clips could not open on Mac lease";
        active=true;
        ++opens;
        return {};
    }
#else
    String open(const String& name,const ClipSet& clips) {
        if (active || name!=devices()[0] || clips.count<2 || clips.count>4) return "Unexpected fake Win selection";
        std::array<voxgleam::playback::Clip,4> tracks{};
        for (int i=0;i<clips.count;++i)
            tracks[static_cast<std::size_t>(i)]={clips.at(i),static_cast<std::size_t>(clips.length)};
        if (!player.prepare(tracks.data(),static_cast<std::size_t>(clips.count),static_cast<unsigned>(clips.rate)))
            return "Generated clips could not open on Common Player";
        active=true;
        ++opens;
        return {};
    }
#endif
    bool render(float* const* pcm,unsigned channels,unsigned frames) {
#if JUCE_MAC
        return Lease::render(token,pcm,channels,frames);
#else
        if (!active) return false;
        player.render(pcm,channels,frames);
        return true;
#endif
    }
};
#if JUCE_MAC
using MacAnalysisOutput=GeneratedFixtureOutput;
#endif
}
#undef START_JUCE_APPLICATION
#define START_JUCE_APPLICATION(AppClass)
#if JUCE_WINDOWS
#define Output GeneratedFixtureOutput
#endif
#include "apps/desktop/main.cpp"
#if JUCE_WINDOWS
#undef Output
namespace voxgleam::rack {
Inventory readEndpointInventory(std::stop_token) noexcept { std::abort(); }
}
#endif

namespace desktop {
struct ProjectOpenFixture {
    using Samples=std::vector<float>;
    static void check(bool ok,const char* label) { if (!ok) throw std::runtime_error(label); }
    template <typename Done>
    static void waitFor(Done done,const char* label) {
        const auto until=Time::getMillisecondCounterHiRes()+30000.;
        while(!done() && Time::getMillisecondCounterHiRes()<until)
            MessageManager::getInstance()->runDispatchLoopUntil(10);
        check(done(),label);
    }
    template <typename Done>
    static void click(TextButton& button,Done done,const char* label) {
        check(button.isShowing() && button.isEnabled(),label);
        button.triggerClick();
        waitFor(done,label);
    }
    static Samples independentPcm(const File& file,std::size_t frames) {
        MemoryBlock bytes;
        check(file.loadFileAsData(bytes) && bytes.getSize()==56+frames*4,"unexpected generated float WAV extent");
        const auto* b=static_cast<const unsigned char*>(bytes.getData());
        check(std::memcmp(b,"RIFF",4)==0 && std::memcmp(b+8,"WAVE",4)==0 &&
              b[20]==3 && b[22]==1 && b[34]==32 && std::memcmp(b+48,"data",4)==0,
              "exported lane not the expected mono Float32 WAV");
        Samples result(frames);
        for (std::size_t i=0;i<frames;++i) {
            const auto* p=b+56+4*i;
            result[i]=std::bit_cast<float>(std::uint32_t(p[0]) | (std::uint32_t(p[1])<<8) |
                                          (std::uint32_t(p[2])<<16) | (std::uint32_t(p[3])<<24));
        }
        return result;
    }
    static std::array<Samples,4> verifyGenerated(Workbench& work,bool requireFour) {
        const auto* clips=work.clipsReady.get();
        const auto manifest=json(work.session.getChildFile("levels.json"));
        const auto* rows=manifest.getProperty("tracks",{}).getArray();
        check(clips && clips->count>=2 && clips->count<=4 && rows && rows->size()==clips->count,
              "no production-generated session/manifest reached the Workbench cache");
        if (requireFour && clips->count!=4) {
            std::cerr<<"Production generated "<<clips->count<<" lanes for built-in synthetic dry WAV\n";
            throw std::runtime_error("expected all four generated lanes to test buttons A through D");
        }
        auto minLevel=std::numeric_limits<double>::infinity(),maxLevel=-minLevel;
        std::array<Samples,4> waves;
        for (int i=0;i<clips->count;++i) {
            const auto label=String::charToString(static_cast<juce_wchar>('A'+i));
            const auto file=label+".wav";
            check((*rows)[i].getProperty("label",{}).toString()==label &&
                  (*rows)[i].getProperty("file",{}).toString()==file,"manifest order changed");
            const auto level=static_cast<double>((*rows)[i].getProperty("integratedLufs",{}));
            minLevel=std::min(minLevel,level);maxLevel=std::max(maxLevel,level);
            auto& pcm=waves[static_cast<std::size_t>(i)];
            pcm=independentPcm(work.session.getChildFile(file),static_cast<std::size_t>(clips->length));
            check(std::equal(pcm.begin(),pcm.end(),clips->at(i)),"cached lane disagrees with generated WAV");
        }
        double minDiff=std::numeric_limits<double>::infinity();
        unsigned pairs=0;
        for (int i=0;i<clips->count;++i) for (int j=0;j<i;++j) {
            const auto& a=waves[static_cast<std::size_t>(j)];
            const auto& b=waves[static_cast<std::size_t>(i)];
            double sum=0;
            for(std::size_t n=0;n<a.size();++n) {
                const double d=static_cast<double>(a[n])-b[n];
                sum+=d*d;
            }
            check(sum>0 && std::isfinite(sum),"two generated buttons are sample-identical or invalid");
            minDiff=std::min(minDiff,std::sqrt(sum/a.size()));
            ++pairs;
        }
        check(std::isfinite(maxLevel-minLevel) && maxLevel-minLevel<=0.5,"production loudness spread exceeded 0.5 LU");
        std::cout<<"Generated "<<clips->count<<" lanes, "<<pairs<<" sample-distinct pairs; "
                 <<"loudness spread "<<maxLevel-minLevel<<" LU; minimum pair RMS difference "
                 <<20*std::log10(minDiff)<<" dBFS\n";
        return waves;
    }
    static constexpr std::size_t block=512,fade=384;
    static std::size_t probeStart(const std::array<Samples,4>& waves,std::initializer_list<unsigned> order) {
        // Materially different files can contain matching silence. Choose a
        // steady part of each played block that distinguishes the selected
        // lane from *every* other lane, so the assertion cannot pass on silence.
        for (std::size_t first=48000+17;first+order.size()*block<waves[0].size();first+=block) {
            auto frame=first;
            bool distinct=true;
            for (const auto lane:order) {
                for (std::size_t other=0;other<waves.size();++other) {
                    if (waves[other].empty() || other==lane) continue;
                    const auto offset=frame+fade-1;
                    if (std::equal(waves[lane].begin()+offset,waves[lane].begin()+frame+block,
                                   waves[other].begin()+offset)) distinct=false;
                }
                frame+=block;
            }
            if (distinct) return first;
        }
        throw std::runtime_error("no distinguishing playback window in the generated phrase");
    }
    static void generate(Workbench& w) {
        const auto prevSession=w.session;
        const auto prevGeneration=w.generation;
        click(w.analyze,[&] { return w.generation!=prevGeneration; },
              "Analyze click never reached Workbench");
        waitFor([&] { return !w.interactionsLocked(); },"generation took too long");
        if (!w.clipsReady || w.session==prevSession)
            throw std::runtime_error("generation did not publish a fresh blind session: "+w.status.getText().toStdString());
    }
    static void run(const File& root) {
        check(root.isDirectory() && fs::is_empty(nativePath(root)),"use an empty fixture folder");
        MainWindow window;
        auto& w=window.workbench();
        auto& out=w.output;
        w.createDemo(root); // actual bundled synthetic dry WAV and asynchronous Workbench import
        waitFor([&] { return w.source && !w.interactionsLocked(); },"built-in demo did not load");
        check(w.parent==root,"demo did not bind generated files to the fixture folder");
        w.goal.setSelectedId(2,sendNotificationSync);
        generate(w);
        const auto waves=verifyGenerated(w,true);
        const auto rawRevision=api::inspectWav(nativePath(w.dry)).revision;
        auto choose=[&](std::size_t lane) {
            click(w.buttons[lane],[&] { return w.selected==lane && w.buttons[lane].getToggleState(); },
                  "generated candidate button did not select the chosen letter");
            for (std::size_t i=0;i<w.buttons.size();++i)
                check(w.buttons[i].getToggleState()==(i==lane),"more than one candidate button is active");
        };
        auto start=[&] {
            const auto beforeScan=out.scans,beforeOpen=out.opens;
            click(w.refresh,[&] { return out.scans==beforeScan+1 && w.devices.getNumItems()==1; },
                  "explicit refresh did not show the fixture endpoint");
            const auto row=w.devices.getItemId(0); // Mac lease ID or Windows row ordinal.
            w.devices.setSelectedId(row,sendNotificationSync);
            check(row>0 && w.devices.getSelectedId()==row && !out.opened(),"bad explicit output selection");
            click(w.play,[&] { return out.opens==beforeOpen+1 && out.player.isPlaying(); },
                  "explicit Play did not reach the in-memory endpoint");
        };
        const auto seek=probeStart(waves,{2,1,3,0,3});
        w.wave.seek(w.start+seek);
        check(w.pendingSeek==seek && !out.opened(),"offline seek did not preserve the selected audition frame");
        choose(2); // C before output creation exercises the initial clip index.
        start();
        std::array<float,block> left{},right{};
        float* pcm[]{left.data(),right.data()};
        auto expectBlock=[&](const auto& lanes,std::size_t first,std::size_t from,std::size_t lane,bool crossing) {
            check(out.render(pcm,2,block),"generated audition was refused at render boundary");
            check(left==right && out.player.position()==first+block,"render did not preserve aligned position");
            if (crossing) {
                const auto blend=lanes[from][first]+(lanes[lane][first]-lanes[from][first])/fade;
                check(std::abs(left[0]-blend)<1e-6f,"lane switch did not start fading on the same frame");
            }
            for (std::size_t n=crossing?fade-1:0;n<block;++n)
                check(left[n]==lanes[lane][first+n],"rendered PCM was not the selected generated lane");
        };
        expectBlock(waves,seek,0,2,true);
        std::size_t previous=2;
        for (const auto lane:{1u,3u,0u}) {
            const auto before=out.player.position();
            choose(lane);
            check(out.player.position()==before && out.opens==1,"switch reset the playhead or recreated the output");
            expectBlock(waves,before,previous,lane,true);
            previous=lane;
        }
        click(w.play,[&] { return !out.player.isPlaying(); },"Pause was ignored");
        const auto paused=out.player.position();
        choose(3);
        check(out.render(pcm,2,block) && out.player.position()==paused &&
              std::all_of(left.begin(),left.end(),[](float x){return x==0.f;}),"paused switch advanced or emitted sound");
        click(w.play,[&] { return out.player.isPlaying(); },"Resume was ignored");
        expectBlock(waves,paused,3,3,false);

#if JUCE_MAC
        const std::weak_ptr<const ClipSet> old=w.clipsReady;
#endif
        const auto oldSession=w.session;
        w.changeRange(w.start+48000/4,w.end); // same input, different exact source range
        check(!out.opened() && !w.clipsReady,"old cache survived source range invalidation");
#if JUCE_MAC
        check(old.expired(),"closed Mac lease retained an old ClipSet");
#endif
        generate(w);
        const auto fresh=verifyGenerated(w,false);
        check(w.session!=oldSession && w.selected==0 && !out.opened() && !w.revealed,
              "regeneration reused the prior session, selection, or output");
        const auto nextSeek=probeStart(fresh,{1});
        w.wave.seek(w.start+nextSeek);
        choose(1);
        start();
        expectBlock(fresh,nextSeek,0,1,true);
        check(api::inspectWav(nativePath(w.dry)).revision==rawRevision,"source WAV was changed");
        w.stop.onClick();
        std::puts("PASS generated Workbench WAVs and cache A-D; mounted buttons matched exact PCM at the same playhead; pause, regeneration, no device");
    }
};
}
int main(int argc,char** argv) try {
    if (argc!=2) return 2;
    juce::ScopedJuceInitialiser_GUI gui;
    desktop::ProjectOpenFixture::run(juce::File::getCurrentWorkingDirectory().getChildFile(argv[1]));
    return 0;
} catch(const std::exception& error) {
    std::fprintf(stderr,"FAIL %s\n",error.what());
    return 1;
}
