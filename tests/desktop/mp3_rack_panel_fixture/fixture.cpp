// Standalone test only. The production RackPanel is included unchanged in one
// translation unit; only its file-choice and codec transport calls are replaced.
// There is no native file picker, user file, audio device, codec process or XPC.
#include "apps/desktop/session.hpp"
#include "apps/desktop/backing_codec_preview.hpp"
#include "apps/desktop/four_band_eq_panel.hpp"
#include "core/rack/endpoint_inventory.hpp"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <functional>
#include <stdexcept>
#include <thread>
#include <vector>

namespace proof {
using namespace std::chrono_literals;
using Clock=std::chrono::steady_clock;
inline std::atomic<unsigned> cancelBegan{},leaveBegan{},cancelReturned{},leaveReturned{},
    staleReads{},expired{},routeReads{};
void require(bool ok,const char* reason) {
    if (!ok) throw std::runtime_error(reason);
}
}
namespace juce {
// The real panel calls launchAsync and queues its own MessageManager callback.
// The fixture gives it one selected file (or dismissal), never opens a dialog.
class RackPreviewProofChooser {
public:
    using Completed=std::function<void(const RackPreviewProofChooser&)>;
    RackPreviewProofChooser(const String&,const File&,const String& pattern) { lastPattern=pattern; }
    ~RackPreviewProofChooser() { if (pending==this) pending=nullptr; }
    void launchAsync(int,Completed complete) {
        proof::require(!pending,"chooser replacement happened before retirement");
        completed_=std::move(complete);
        pending=this;
    }
    const File& getResult() const noexcept { return result_; }
    static void settle(File file) {
        proof::require(pending!=nullptr,"fixture picker is not active");
        auto* current=pending;
        current->result_=std::move(file);
        current->completed_(*current);
    }
    static inline RackPreviewProofChooser* pending{};
    static inline String lastPattern;
private:
    File result_;
    Completed completed_;
};
}
namespace voxgleam::desktop {
#if defined(VG_NATIVE_MP3_RACK_FIXTURE)
rack::BackingPreview nativeRackProofRead(const std::filesystem::path&,std::stop_token,
                                         std::atomic<unsigned>&,std::atomic<unsigned>&,std::atomic<unsigned>&);
bool nativeRackProofReady(bool leaving);
bool nativeRackProofRejected();
#endif
rack::BackingPreview rackPreviewProofRead(const std::filesystem::path& p,std::stop_token stop) {
    namespace dd=app::detail;
    using namespace std::chrono_literals;
    if (p.extension()==".wav") return readDesktopBackingPreview(p,stop); // real WAV + real preview
    const auto name=p.filename().string();
    if (name=="stale.mp3") ++proof::staleReads;
#if defined(VG_NATIVE_MP3_RACK_FIXTURE)
    if (name!="stale.mp3" && name!="strict-drain.mp3") return nativeRackProofRead(p,stop,proof::cancelReturned,proof::leaveReturned,proof::expired);
#endif
    if (name=="timeout.mp3") {
        std::this_thread::sleep_for(35ms); // deterministic simulated transport deadline
        ++proof::expired;
        throw dd::Invalid("synthetic transport deadline");
    }
    if (name=="cancel.mp3" || name=="leave.mp3") {
        ++(name=="cancel.mp3"?proof::cancelBegan:proof::leaveBegan);
        const auto until=proof::Clock::now()+1s;
        while (!stop.stop_requested() && proof::Clock::now()<until) std::this_thread::sleep_for(1ms);
        proof::require(stop.stop_requested(),"workbench did not cancel the stale import");
        ++(name=="cancel.mp3"?proof::cancelReturned:proof::leaveReturned);
        // Deliberately return valid-looking success despite stop. RackPanel,
        // rather than this fake transport, must suppress the late preview.
    }
    const app::SourceRevision revision{4590,{},48000,32,0x6d703320u,2,0,25344};
    rack::BackingPreview accepted{p,{48000,32,0x6d703320u,2,25344,revision}};
    for (unsigned i=0;i<rack::backingPreviewBins;++i) {
        const float offset=static_cast<float>(i%53)/120.f;
        accepted.left[i]={-.27f,.4f+offset};
        accepted.right[i]={-.4f-offset,.19f};
    }
    return accepted;
}
}

#if defined(__APPLE__)
namespace voxgleam::rack {
Inventory readEndpointInventory(std::stop_token) noexcept { ++proof::routeReads; return {}; }
}
#endif

#define FileChooser RackPreviewProofChooser
#define readDesktopBackingPreview rackPreviewProofRead
#include "apps/desktop/rack_panel.hpp"
#undef readDesktopBackingPreview
#undef FileChooser

namespace proof {
namespace fs=std::filesystem;
constexpr int width=1120,height=660;

class Inputs {
public:
    Inputs() {
        dir=juce::File::getSpecialLocation(juce::File::tempDirectory)
            .getChildFile("vg-rack-mp3-"+juce::Uuid().toString());
        require(fs::create_directory(::desktop::nativePath(dir)),"fixture directory not created exclusively");
        wav=dir.getChildFile("original.wav");
        std::ofstream out(::desktop::nativePath(wav),std::ios::binary|std::ios::out);
        out.exceptions(std::ios::failbit|std::ios::badbit);
        using voxgleam::app::detail::integer;
        constexpr unsigned samples=44100, bytes=2*samples;
        out.write("RIFF",4); integer(out,36+bytes,4); out.write("WAVEfmt ",8);
        integer(out,16,4); integer(out,1,2); integer(out,1,2); integer(out,44100,4);
        integer(out,88200,4); integer(out,2,2); integer(out,16,2); out.write("data",4); integer(out,bytes,4);
        for (unsigned i=0;i<samples;++i)
            integer(out,static_cast<std::uint16_t>((i/100)%2==0?2450:-2450),2);
        out.close();
        require(wav.loadFileAsData(original),"cannot prove the original bytes");
    }
    ~Inputs() { if (dir.isDirectory()) (void)dir.deleteRecursively(); }
    juce::File virtualFile(const char* name) const { return dir.getChildFile(name); }
    bool sameOriginal() const {
        juce::MemoryBlock compared;
        return wav.loadFileAsData(compared) && original==compared;
    }
    juce::File dir,wav;
    juce::MemoryBlock original;
};

class CaseWindow final : public juce::DocumentWindow {
public:
    CaseWindow() : DocumentWindow("VoxGleam test-only rack preview",juce::Colours::black,0) {}
    void closeButtonPressed() override { juce::MessageManager::getInstance()->stopDispatchLoop(); }
};

struct BlockedReaders {
    std::atomic_bool inventoryEntered{}, backingEntered{}, releaseReader{}, releaseThread{}, inThreadTail{},
        inventorySawStop{}, backingSawStop{};
    std::atomic<unsigned> inventoryCalls{};
    static void wait(const std::atomic_bool& go) {
        while(!go.load()) std::this_thread::sleep_for(1ms);
    }
    struct NativeThreadCleanup {
        std::shared_ptr<BlockedReaders> hold;
        ~NativeThreadCleanup() {
            hold->inThreadTail=true;
            BlockedReaders::wait(hold->releaseThread);
        }
    };
};

class UiFixture final : private juce::Timer {
    enum class Stage { wav, mp3, failed, cancelling, cancelled, timedOut, stale, leaving, left,
                       bothReaders, threadExit, retired, newInventory, done };
    using Pixels=std::vector<std::uint8_t>;
public:
    UiFixture() {
        panel.setSize(width,height);
        window.setContentNonOwned(&panel,true);
        window.centreWithSize(width,height);
        window.setVisible(true);
        require(panel.getPeer()!=nullptr,"expected actual native host window");
        choice(input.wav);
        startTimer(10);
    }
    ~UiFixture() override {
        stopTimer(); window.clearContentComponent();
        fakes->releaseReader=true; fakes->releaseThread=true;
    }
    bool passed() const noexcept { return stage==Stage::done; }
private:
    ::desktop::RackPanel::Readers wire() {
        return {
            [fake=fakes](std::stop_token stop) -> voxgleam::rack::Inventory {
                if(++fake->inventoryCalls==1) {
                    thread_local BlockedReaders::NativeThreadCleanup retire{fake};
                    fake->inventoryEntered=true;
                    BlockedReaders::wait(fake->releaseReader);
                    fake->inventorySawStop=stop.stop_requested();
                }
                return {voxgleam::rack::InventoryStatus::ok,7,8,3};
            },
            [fake=fakes](const fs::path& p,std::stop_token stop) {
                if(p.filename()=="strict-drain.mp3") {
                    fake->backingEntered=true;
                    BlockedReaders::wait(fake->releaseReader);
                    fake->backingSawStop=stop.stop_requested();
                }
#if defined(VG_NATIVE_MP3_RACK_FIXTURE)
                require(p.extension()!=".mp3","MP3 bypassed the opt-in reader");
#endif
                return voxgleam::desktop::rackPreviewProofRead(p,stop);
            },
#if defined(VG_NATIVE_MP3_RACK_FIXTURE)
            [fake=fakes](const fs::path& p,std::stop_token stop) {
                if(p.filename()=="strict-drain.mp3") {
                    fake->backingEntered=true;
                    BlockedReaders::wait(fake->releaseReader);
                    fake->backingSawStop=stop.stop_requested();
                }
                return voxgleam::desktop::rackPreviewProofRead(p,stop);
            },
#endif
        };
    }
    juce::TextButton& scanButton() {
        auto* b=dynamic_cast<juce::TextButton*>(panel.findChildWithID("rack.inventory"));
        require(b!=nullptr,"missing inventory action");
        return *b;
    }
    juce::TextButton& importButton(bool cancelling) {
        const auto text=juce::String::fromUTF8(cancelling?"取消导入":"导入伴奏");
        for (int i=0;i<panel.getNumChildComponents();++i)
            if (auto* b=dynamic_cast<juce::TextButton*>(panel.getChildComponent(i));
                b && b->getButtonText()==text && b->isEnabled())
                return *b;
        throw std::runtime_error("actual RackPanel import/cancel button not available");
    }
    void openChooser() {
        importButton(false).onClick();
#if defined(VG_NATIVE_MP3_RACK_FIXTURE)
        require(juce::RackPreviewProofChooser::lastPattern.contains("*.mp3"),"opt-in chooser did not expose MP3");
#else
        require(!juce::RackPreviewProofChooser::lastPattern.contains("*.mp3"),"default chooser unexpectedly exposes MP3");
#endif
    }
    void choice(const juce::File& f) { openChooser(); juce::RackPreviewProofChooser::settle(f); }
    void next(Stage s) { stage=s; fence=Clock::now()+4s; }
    Pixels wavePixels() {
        const auto image=panel.createComponentSnapshot(panel.getLocalBounds());
        require(image.isValid() && image.getWidth()>=1000 && image.getHeight()>=420,"actual rack raster missing");
        Pixels out;
        // Only green strokes in the central waveform viewport, not labels,
        // buttons, lower EQ, or progress text. This is the actual paint(), not
        // an independently imitated waveform renderer.
        for (int y=115;y<386;++y) for (int x=240;x<650;++x) {
            const auto c=image.getPixelAt(x,y);
            out.push_back(c.getGreen()>175 && int(c.getGreen())-c.getRed()>30 &&
                          int(c.getGreen())-c.getBlue()>35);
        }
        return out;
    }
    void confirmKeepsOld(const char* outcome) {
        require(panel.selectedBackingPreview()==replacement,"accepted preview identity changed");
        require(wavePixels()==expected,"painted waveform changed");
        require(!panel.armEnabled() && panel.state()==voxgleam::rack::PanelState::disconnected &&
                !routeReads.load(),"preview authorized or touched an audio route");
        std::printf("PASS %s: original accepted stereo raster and preview retained\n",outcome);
    }
    void timerCallback() override {
        try {
            require(Clock::now()<fence,"RackPanel fixture timed out");
            switch (stage) {
                case Stage::wav: {
                    if (panel.selectingBackingPreview()) return;
                    const auto wav=panel.selectedBackingPreview();
                    require(wav && wav->source==::desktop::nativePath(input.wav) &&
                            wav->info.channels==1 && wav->info.sampleRate==44100,"real WAV was not selected");
                    before=wavePixels();
                    require(std::count(before.begin(),before.end(),1)>50,"original WAV waveform was not drawn");
                    std::puts("PASS real mono WAV through existing reader, native RackPanel painted waveform");
                    choice(input.virtualFile("replacement.mp3")); next(Stage::mp3); return;
                }
                case Stage::mp3:
                    if (panel.selectingBackingPreview()) return;
                    replacement=panel.selectedBackingPreview();
                    expected=wavePixels();
                    require(replacement && replacement->info.channels==2 &&
                        replacement->source.filename()=="replacement.mp3" && before!=expected &&
                        std::count(expected.begin(),expected.end(),1)>50,
                        "accepted test transport result did not replace WAV with distinct stereo raster");
                    std::puts("PASS stereo replacement repainted the existing waveform panel");
                    before.clear();
#if defined(VG_NATIVE_MP3_RACK_FIXTURE)
                    choice(input.virtualFile("wrong-magic.mp3")); next(Stage::failed); return;
#else
                    choice(input.virtualFile("cancel.mp3")); next(Stage::cancelling); return;
#endif
                case Stage::failed:
                    if (panel.selectingBackingPreview()) return;
#if defined(VG_NATIVE_MP3_RACK_FIXTURE)
                    require(voxgleam::desktop::nativeRackProofRejected(),"native wrong signature was not exercised");
#endif
#if defined(VG_NATIVE_MP3_RACK_FIXTURE)
                    require(voxgleam::desktop::nativeRackProofRejected(),"native wrong signature was not exercised");
#endif
                    confirmKeepsOld("bad signature replacement");
                    choice(input.virtualFile("cancel.mp3")); next(Stage::cancelling); return;
                case Stage::cancelling:
#if defined(VG_NATIVE_MP3_RACK_FIXTURE)
                    if (!voxgleam::desktop::nativeRackProofReady(false)) return;
#else
                    if (!cancelBegan.load()) return;
#endif
                    importButton(true).onClick();
                    next(Stage::cancelled); return;
                case Stage::cancelled:
                    if (panel.selectingBackingPreview()) return;
                    require(cancelReturned.load()==1,"explicit cancellation never reached test transport");
                    confirmKeepsOld("explicit Cancel");
                    choice(input.virtualFile("timeout.mp3")); next(Stage::timedOut); return;
                case Stage::timedOut:
                    if (panel.selectingBackingPreview()) return;
                    require(expired.load()==1,"fake deadline was not exercised");
                    confirmKeepsOld("transport deadline");
                    choice(input.virtualFile("stale.mp3")); // message is now queued, worker not started
                    panel.leave(); // revoke the earlier chooser generation
                    openChooser();
                    juce::RackPreviewProofChooser::settle({}); // newer picker explicitly cancelled
                    next(Stage::stale); return;
                case Stage::stale:
                    if (panel.selectingBackingPreview()) return;
                    require(!staleReads.load(),"stale chooser generation dispatched transport");
                    confirmKeepsOld("stale queued first chooser did not start transport");
                    choice(input.virtualFile("leave.mp3")); next(Stage::leaving); return;
                case Stage::leaving:
#if defined(VG_NATIVE_MP3_RACK_FIXTURE)
                    if (!voxgleam::desktop::nativeRackProofReady(true)) return;
#else
                    if (!leaveBegan.load()) return;
#endif
                    panel.setVisible(false);
                    panel.leave(); // same callback used when leaving the rack
                    panel.setVisible(true);
                    next(Stage::left); return;
                case Stage::left:
                    if (panel.selectingBackingPreview()) return;
                    require(leaveReturned.load()==1,"leave never cancelled test transport");
                    confirmKeepsOld("rack leave/reenter with cancelled worker");
                    require(input.sameOriginal(),"source WAV was modified");
                    std::puts("PASS synthetic WAV bytes unchanged and no native picker or audio output");
                    scanButton().onClick();
                    choice(input.virtualFile("strict-drain.mp3"));
                    next(Stage::bothReaders); return;
                case Stage::bothReaders:
                    if(!fakes->inventoryEntered || !fakes->backingEntered) return;
                    earlier=panel.leave();
                    exact=panel.leave();
                    require(panel.state()==voxgleam::rack::PanelState::disconnected &&
                            !panel.armEnabled() && !scanButton().isEnabled() &&
                            !panel.readersDrained(earlier) && !panel.readersDrained(exact),
                            "cancel/disconnected considered a drain receipt");
                    fakes->releaseReader=true;
                    next(Stage::threadExit); return;
                case Stage::threadExit:
                    if(!fakes->inThreadTail || panel.selectingBackingPreview()) return;
                    require(fakes->inventorySawStop && fakes->backingSawStop &&
                            !panel.readersDrained(exact) && !scanButton().isEnabled(),
                            "reader return before thread cleanup counted as drain");
                    confirmKeepsOld("both readers returned, inventory owner still held by thread cleanup");
                    fakes->releaseThread=true;
                    next(Stage::retired); return;
                case Stage::retired:
                    if(!panel.readersDrained(exact)) return;
                    require(!panel.readersDrained(earlier) && scanButton().isEnabled(),"old leave ticket survived");
                    confirmKeepsOld("newest leave drained both readers; late observations suppressed");
                    scanButton().onClick();
                    require(!panel.readersDrained(exact),"new inventory kept previous drain");
                    next(Stage::newInventory); return;
                case Stage::newInventory: {
                    if(panel.state()!=voxgleam::rack::PanelState::candidates) return;
                    require(fakes->inventoryCalls==2,"new inventory did not prepare its own receipt");
                    const auto fresh=panel.leave();
                    ::desktop::RackPanel other;
                    require(panel.readersDrained(fresh) && !panel.readersDrained(exact) && !other.readersDrained(fresh),
                            "drain reused older generation or wrong instance");
                    std::puts("PASS exact RackPanel drain generation and instance, no device open");
                    next(Stage::done); stopTimer();
                    juce::MessageManager::getInstance()->stopDispatchLoop(); return;
                }
                default: return;
            }
        } catch (const std::exception& e) {
            std::fprintf(stderr,"FAIL %s\n",e.what());
            stopTimer();
            juce::MessageManager::getInstance()->stopDispatchLoop();
        }
    }

    Inputs input;
    std::shared_ptr<BlockedReaders> fakes=std::make_shared<BlockedReaders>();
    ::desktop::RackPanel panel{wire()};
    ::desktop::RackPanel::ReadDrainTicket earlier,exact;
    CaseWindow window;
    Stage stage{Stage::wav};
    Clock::time_point fence=Clock::now()+4s;
    Pixels before,expected;
    std::shared_ptr<const voxgleam::rack::BackingPreview> replacement;
};
}

#if defined(VG_NATIVE_MP3_RACK_FIXTURE)
int vgNativeProofChild(int,char**);
#endif
int main(int argc,[[maybe_unused]] char** argv) try {
#if defined(VG_NATIVE_MP3_RACK_FIXTURE)
    if (argc!=1) return vgNativeProofChild(argc,argv);
#endif
    proof::require(argc==1,"fixture accepts no user media or paths");
    juce::ScopedJuceInitialiser_GUI gui;
    proof::UiFixture fixture;
    juce::MessageManager::getInstance()->runDispatchLoop();
    return fixture.passed()?0:1;
} catch (const std::exception& e) {
    std::fprintf(stderr,"FAIL %s\n",e.what());
    return 1;
}
