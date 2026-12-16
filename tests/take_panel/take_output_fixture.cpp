#include "apps/desktop/take_output_panel.hpp"
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <thread>
#ifndef _WIN32
#include <csignal>
#include <sys/resource.h>
#endif

namespace {
using namespace juce;
using desktop::OutputNotice;
using desktop::TakeOutputPanel;
using desktop::TakeOutputPort;
using desktop::TakePanelSnapshot;
namespace routing=voxgleam::routing;
namespace rack=voxgleam::rack;
namespace rec=voxgleam::recording;
namespace fs=std::filesystem;

class Fixture final : public Component, private Timer, private TakeOutputPort {
public:
    explicit Fixture(fs::path directory) : directory_(std::move(directory)),panel_(*this) {
        for(auto* b:{&connect_,&gapButton_,&stallButton_}) addAndMakeVisible(*b);
        addAndMakeVisible(badge_);
        badge_.setColour(Label::textColourId,Colour::fromRGB(171,232,167));
        badge_.setText("SYNTHETIC / OFFLINE",dontSendNotification);
        connect_.onClick=[this] {if(ready_) detach(OutputNotice::captureLost); else connect();};
        gapButton_.onClick=[this] { if(ready_) injectGap_.store(true); };
        stallButton_.setClickingTogglesState(true);
        stallButton_.onClick=[this] { stall_=stallButton_.getToggleState(); };
        addAndMakeVisible(panel_);
        setSize(760,330);
        startTimerHz(30);
    }
    ~Fixture() override {
        stopTimer();
        detach(OutputNotice::captureLost);
    }
    void resized() override {
        auto r=getLocalBounds();
        auto tests=r.removeFromTop(35).reduced(12,3);
        badge_.setBounds(tests.removeFromLeft(178));
        connect_.setBounds(tests.removeFromLeft(114).reduced(2,0));
        gapButton_.setBounds(tests.removeFromLeft(98).reduced(2,0));
        stallButton_.setBounds(tests.removeFromLeft(130).reduced(2,0));
        panel_.setBounds(r);
    }
    void paint(Graphics& g) override {g.fillAll(Colour::fromRGB(15,24,27));}
private:
    static constexpr unsigned hz=48000, n=256;
    static constexpr auto first=(std::uint64_t{1}<<35)+19;
    static unsigned encode(routing::DualControls c) noexcept {
        const auto flags=(c.monitor.enabled?1u:0u)|(c.monitor.mute?2u:0u)|
            (c.stream.enabled?4u:0u)|(c.stream.mute?8u:0u)|(c.monitorVoice?16u:0u);
        return flags | (unsigned(std::lround(c.monitor.gain*100.f))<<8) |
                       (unsigned(std::lround(c.stream.gain*100.f))<<16);
    }
    static routing::DualControls decode(unsigned v) noexcept {
        return {{bool(v&1),bool(v&2),float((v>>8)&255)/100.f},
                {bool(v&4),bool(v&8),float((v>>16)&255)/100.f},bool(v&16)};
    }
    static unsigned encodeMeter(routing::BusMeter m) noexcept {
        return unsigned(std::lround(m.peak*1000.f)) | (m.active?65536u:0u) | (m.limited?131072u:0u);
    }
    static routing::BusMeter meter(const std::atomic<unsigned>& value) noexcept {
        const auto v=value.load();
        return {bool(v&65536u),float(v&65535u)/1000.f,bool(v&131072u)};
    }
    TakePanelSnapshot snapshot() const override {
        const auto p=graph_.phase();
        auto note=notice_;
        switch(p) {
            case routing::TakePhase::awaitingBlock: note=OutputNotice::queued; break;
            case routing::TakePhase::capturing: note=OutputNotice::recording; break;
            case routing::TakePhase::stopRequested: note=OutputNotice::stopping; break;
            case routing::TakePhase::ended: note=OutputNotice::writing; break;
            default: break;
        }
        const bool route=ready_ && graph_.canSubmit(epoch_);
        return {true,route,false,{route,route},controls_,meter(local_),meter(stream_),note,
                note==OutputNotice::saved?lastFrames_:elapsed_.load(),hz,"Fixture folder"};
    }
    void selectFolder() override {} // Destination set by the explicit fixture argument only.
    void record(rec::Tracks chosen) override {
        if (!ready_ || !graph_.canSubmit(epoch_)) return;
        const auto next=directory_/("take-"+std::to_string(++takeSequence_));
        const auto reply=graph_.requestTake(epoch_,next,chosen);
        if(reply.result==routing::TakeStart::requested) {
            notice_=OutputNotice::queued; lastFrames_=lastFirst_=lastEnd_=0;
            elapsed_.store(0);
        } else if(reply.result==routing::TakeStart::writerRejected) {
            notice_=reply.writer==rec::TakeStatus::destinationExists?OutputNotice::targetExists:OutputNotice::writeFailed;
        }
    }
    void stopRecording() override {
        if(graph_.requestStop(epoch_)) notice_=OutputNotice::stopping;
    }
    void updateBuses(routing::DualControls c) override {
        if(!ready_ || !graph_.canSubmit(epoch_)) return;
        // One lock-free packed snapshot; the RT thread never touches JUCE or UI values.
        controls_=c;
        realtime_.store(encode(c),std::memory_order_release);
    }
    void connect() {
        if(ready_ || !graph_.connectQuiescent({++epoch_,hz,n,rack::Clock::commonCallback,
                                              true,{true,true},{true,true}})) return;
        ready_=true;
        stopReason_=OutputNotice::captureLost;
        drop_.store(routing::GraphDrop::none);
        injectGap_.store(false);
        stall_=false;
        stallButton_.setToggleState(false,dontSendNotification);
        controls_={};
        realtime_.store(encode(controls_));
        elapsed_.store(0);
        local_.store(0); stream_.store(0);
        notice_=OutputNotice::ready;
        connect_.setButtonText("Detach clock");
        audio_=std::jthread([this,id=epoch_](std::stop_token stop) { synthetic(id,stop); });
    }
    void synthetic(rack::Id id,const std::stop_token& stop) noexcept {
        using Lane=std::array<float,n>;
        Lane voice,raw,dry,backL,backR,wetL,wetR,mixL,mixR,earL,earR,liveL,liveR;
        voice.fill(.25f); raw.fill(-.375f); dry.fill(-.125f); backL.fill(.125f); backR.fill(-.25f);
        wetL.fill(.0625f); wetR.fill(.125f); mixL.fill(.4375f); mixR.fill(.125f);
        raw[17]=-.75f; dry[21]=-.5f; wetL[21]=.25f; mixL[21]=.625f;
        unsigned currentBlocks=0;
        auto due=std::chrono::steady_clock::now();
        for(auto timestamp=first;!stop.stop_requested();timestamp+=n) {
            if (injectGap_.exchange(false)) ++timestamp;
            const routing::GraphBlock b{timestamp,n,{voice,backL,backR,wetL,wetR,raw},dry,{mixL,mixR}};
            const auto r=graph_.render(id,b,{{earL,earR},{liveL,liveR}},
                                      decode(realtime_.load(std::memory_order_acquire)));
            if(!r.usable() || !graph_.canSubmit(id)) {
                local_.store(0); stream_.store(0); drop_.store(r.drop);
                break;
            }
            local_.store(encodeMeter(r.buses.monitor)); stream_.store(encodeMeter(r.buses.stream));
            if (r.take==routing::TakePhase::capturing) elapsed_.store(++currentBlocks*n);
            else currentBlocks=0;
            due+=std::chrono::microseconds(5333);
            std::this_thread::sleep_until(due);
        }
    }
    void detach(OutputNotice n) {
        if(!ready_) return;
        stopReason_=n;
        (void)graph_.revoke(epoch_);
        audio_.request_stop();
        if(audio_.joinable()) audio_.join();
        if(!graph_.closedAndDrained(epoch_)) std::terminate(); // verified fixture lease closure
        local_.store(0); stream_.store(0);
        controls_={};
        realtime_.store(encode(controls_));
        ready_=false;
        stall_=false;
        stallButton_.setToggleState(false,dontSendNotification);
        connect_.setButtonText("Ready clock");
        notice_=OutputNotice::unavailable;
        closeTake();
    }
    void closeTake() {
        const auto done=graph_.service();
        if(!done) return;
        lastFrames_=done->writer.frames; lastFirst_=done->firstFrame; lastEnd_=done->endFrame;
        lastWriter_=int(done->writer.status);
        if(done->reason==routing::TakePhase::graphFault) {
            notice_=stopReason_;
            elapsed_.store(0);
            return;
        }
        switch(done->writer.status) {
            case rec::TakeStatus::published: notice_=OutputNotice::saved; break;
            case rec::TakeStatus::queueFull: notice_=OutputNotice::queueFull; break;
            case rec::TakeStatus::noFrames: notice_=OutputNotice::noFrames; break;
            case rec::TakeStatus::frameGap: notice_=OutputNotice::frameGap; break;
            case rec::TakeStatus::invalidBlock: case rec::TakeStatus::nonFinite:
                notice_=OutputNotice::invalidAudio; break;
            case rec::TakeStatus::destinationExists: notice_=OutputNotice::targetExists; break;
            default: notice_=OutputNotice::writeFailed; break;
        }
        if(notice_!=OutputNotice::saved) elapsed_.store(0);
    }
    void timerCallback() override {
        const auto why=drop_.load();
        if(ready_ && why!=routing::GraphDrop::none)
            detach(why==routing::GraphDrop::discontinuity?OutputNotice::frameGap:OutputNotice::captureLost);
        const auto phase=graph_.phase();
        if(!stall_ || phase==routing::TakePhase::writerFault || phase==routing::TakePhase::graphFault)
            closeTake();
        panel_.refresh();
        const auto s=snapshot();
        const auto status=dynamic_cast<Label*>(panel_.findChildWithID("take.status"));
        const auto action=panel_.findChildWithID("take.record");
        const auto* focus=Component::getCurrentlyFocusedComponent();
        const auto selected=[&](int i) {
            const auto* b=dynamic_cast<TextButton*>(panel_.findChildWithID("take.track."+String(i)));
            return b && b->getToggleState()?1:0;
        };
        String ln="ready="+String(s.canRecord?1:0)+" record="+String(action && action->isEnabled()?1:0)
            +" tracks="+String(selected(0))+String(selected(1))+String(selected(2))+String(selected(3))
            +" phase="+String(int(graph_.phase()))+" writer="+String(lastWriter_)
            +" frames="+String(lastFrames_)+" range="+String(lastFirst_)+":"+String(lastEnd_)
            +" monitor="+String(s.monitor.peak,3)+" stream="+String(s.broadcast.peak,3)
            +" focus="+(focus?focus->getComponentID():String{})
            +" status="+(status?status->getText():String{});
        if(last_!=ln) { last_=ln; std::cout<<ln<<std::endl; }
    }

    fs::path directory_;
    routing::TakeGraph graph_;
    std::atomic<unsigned> realtime_{encode({})},local_{},stream_{};
    std::atomic<std::uint64_t> elapsed_{};
    std::atomic<routing::GraphDrop> drop_{routing::GraphDrop::none};
    std::atomic<bool> injectGap_{};
    std::jthread audio_;
    routing::DualControls controls_;
    rack::Id epoch_{};
    unsigned takeSequence_{};
    std::uint64_t lastFrames_{},lastFirst_{},lastEnd_{};
    int lastWriter_{-1};
    bool ready_{},stall_{};
    OutputNotice notice_{OutputNotice::unavailable},stopReason_{OutputNotice::captureLost};
    TextButton connect_{"Ready clock"},gapButton_{"Gap"},stallButton_{"Stall writer"};
    Label badge_;
    String last_;
    TakeOutputPanel panel_;
};

class Window final : public DocumentWindow {
public:
    explicit Window(fs::path path) : DocumentWindow("VoxGleam take output fixture",Colours::black,closeButton) {
        setUsingNativeTitleBar(false);
        setResizable(true,false);
        setResizeLimits(545,306,1350,640);
        setContentOwned(new Fixture(std::move(path)),true);
        centreWithSize(760,350);
        setVisible(true);
    }
    void closeButtonPressed() override { JUCEApplication::getInstance()->systemRequestedQuit(); }
};
class TestApp final : public JUCEApplication {
public:
    const String getApplicationName() override {return "VoxGleam Take Output Fixture";}
    const String getApplicationVersion() override {return "1";}
    void initialise(const String&) override try {
        const auto args=getCommandLineParameterArray();
        if(args.isEmpty() || args.size()>2) throw std::invalid_argument("pass an existing empty fixture directory");
        const auto utf8=args[0].toStdString();
        auto p=fs::absolute(fs::path(std::u8string(utf8.begin(),utf8.end())));
        if(!fs::is_directory(p) || !fs::is_empty(p)) throw std::invalid_argument("fixture destination is not empty");
        if(args.size()==2) {
#ifndef _WIN32
            rlimit limit{};
            if(args[1]!="--disk-limit" || getrlimit(RLIMIT_FSIZE,&limit)!=0) throw std::runtime_error("fixture limit");
            limit.rlim_cur=8192;
            if(std::signal(SIGXFSZ,SIG_IGN)==SIG_ERR || setrlimit(RLIMIT_FSIZE,&limit)!=0) throw std::runtime_error("fixture limit");
#else
            throw std::runtime_error("file-size fixture not available");
#endif
        }
        window_=std::make_unique<Window>(p);
    } catch(const std::exception& e) {
        std::cerr<<"fixture error: "<<e.what()<<std::endl;
        setApplicationReturnValue(2);
        quit();
    }
    void shutdown() override {window_.reset();}
private:
    std::unique_ptr<Window> window_;
};
}
START_JUCE_APPLICATION(TestApp)
