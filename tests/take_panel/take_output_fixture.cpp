#include "apps/desktop/rack_take_wiring.hpp"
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

// Exercise distinct prerequisites without using the native picker/device.
void routeCheck() {
    const auto check=[](bool yes,const char* why) {if(!yes) throw std::runtime_error(why);};
    const auto text=[](const char* value) {return String::fromUTF8(value);};
    struct Port final : TakeOutputPort {
        TakePanelSnapshot state;
        unsigned actions{};
        [[nodiscard]] TakePanelSnapshot snapshot() const override {return state;}
        void selectFolder() override {++actions;}
        void record(rec::Tracks,rack::Id) override {++actions;}
        void stopRecording() override {++actions;}
        void updateBuses(routing::DualControls) override {++actions;}
    } port;
    desktop::TakeOutputPanel panel(port);
    panel.setSize(880,405);
    const auto label=[&](const char* id)->const Label& {
        const auto* item=dynamic_cast<Label*>(panel.findChildWithID(id));
        check(item!=nullptr,id);
        return *item;
    };
    const auto button=[&](const char* id)->TextButton& {
        auto* item=dynamic_cast<TextButton*>(panel.findChildWithID(id));
        check(item!=nullptr,id);
        return *item;
    };
    const auto& why=label("take.status");
    const auto& capture=label("take.route");
    const auto& monitoring=label("take.monitor.readiness");
    const auto& broadcast=label("take.broadcast.readiness");
    auto& record=button("take.record");
    auto& s=port.state;
    s.route=desktop::TakeRouteEvidence{};
    s.canChooseFolder=true;
    panel.refresh();
    check(why.getText()==text("未接入已验证的采集路由 · 可先选目录和分轨") &&
          capture.getText()==text("采集未准备") &&
          broadcast.getText()==text("未接入") &&
          button("take.folder").isEnabled() && !record.isEnabled(),"no native lease");
    s.route->folderChosen=true;
    panel.refresh();
    check(why.getText()==text("目录已选 · 等待已验证的采集路由") && !record.isEnabled(),"folder is not a lease");
    s.notice=OutputNotice::ready;
    s.route->captureReady=true;
    s.route->folderChosen=false;
    s.pairs={true,false};
    panel.refresh();
    check(capture.getText()==text("采集已准备") && why.getText()==text("请选择本地保存目录") &&
          monitoring.getText()==text("未启用") && broadcast.getText()==text("无通道") &&
          !button("take.broadcast.on").isEnabled() && !record.isEnabled(),"route missing only a folder");
    check(broadcast.getDescription().contains(text("不会复用监听通道")),"unsafe channel advice");
    s.route->folderPickerOpen=true;
    s.canChooseFolder=false;
    panel.refresh();
    check(why.getText()==text("完成或取消目录选择") && !button("take.folder").isEnabled(),"picker is not a route error");
    s.route->folderPickerOpen=false;
    s.route->folderChosen=true;
    s.canRecord=true;
    s.pairs={false,true};
    s.controls.stream={true,true,.5f};
    button("take.track.0").setToggleState(false, dontSendNotification);
    panel.refresh();
    check(why.getText()==text("勾选至少一条分轨") && !record.isEnabled() &&
          monitoring.getText()==text("无通道") && broadcast.getText()==text("已静音") &&
          !button("take.monitor.on").isEnabled() && button("take.broadcast.on").isEnabled(),
          "stream-only route or empty selection");
    s.controls.stream.mute=false;
    button("take.track.0").setToggleState(true,dontSendNotification);
    panel.refresh();
    check(why.getText().contains(text("不会自动开启监听或推流")) && record.isEnabled() &&
          broadcast.getText()==text("已启用"),"separate output intent");
    s.notice=OutputNotice::recording;
    panel.refresh();
    check(record.isEnabled() && why.getText()==text("录音中") &&
          !button("take.track.0").isEnabled(),"guide overrode active transport");
    s.notice=OutputNotice::writeFailed;
    s.route->folderPickerOpen=true;
    panel.refresh();
    check(why.getText()==text("写盘失败 · 未保存") &&
          record.getTooltip()==text("完成或取消目录选择"),"guide overrode terminal receipt");
    s.notice=OutputNotice::unavailable;
    s.route=desktop::TakeRouteEvidence{true,true,false,true};
    s.canRecord=false;
    s.canChooseFolder=false;
    panel.refresh();
    check(why.getText()==text("仅显示收到的状态 · 不接管设备") &&
          !record.isEnabled() && !port.actions,"observation inferred a start");
    std::cout<<"PASS route help: independent capture/folder/picker/stems, monitor-only/stream-only, busy/error priority, no action"<<std::endl;
}

// Exercise the actual owner, snapshot and label. Only the clock and taps
// are synthetic. No chooser, native audio, user folder or stream is opened.
void receiptCheck(const fs::path& directory) {
    auto check=[](bool ok,const char* why){if(!ok) throw std::runtime_error(why);};
    desktop::RackTakeBridge owner;
    desktop::RackTakeController port(owner);
    TakeOutputPanel panel(port);
    panel.setSize(545,260);
    auto* status=dynamic_cast<Label*>(panel.findChildWithID("take.status"));
    const auto* time=dynamic_cast<Label*>(panel.findChildWithID("take.clock"));
    auto* manifest=dynamic_cast<TextEditor*>(panel.findChildWithID("take.manifest"));
    auto* dryButton=dynamic_cast<TextButton*>(panel.findChildWithID("take.track.1"));
    check(status && time && manifest && dryButton,"receipt labels");
    check(!manifest->isVisible(),"no room at compact height");
    panel.setSize(856,405); // minimum desktop workbench content after tabs
    check(manifest->isVisible() && manifest->isReadOnly() &&
          manifest->getText().contains(String::fromUTF8("仅预览")) &&
          manifest->getText().contains(String::fromUTF8("raw.wav · 单声道")) &&
          !manifest->getText().contains("dry.wav"),"incorrect initial preview");
    dryButton->setToggleState(true,dontSendNotification);
    panel.refresh();
    check(manifest->getText().contains(String::fromUTF8("dry.wav · 单声道")) &&
          !manifest->getText().contains("wet.wav"),"preview did not follow selection");
    auto savedFiles=[&](unsigned mask,unsigned frames) {
        const auto dir=owner.publishedTake();
        check(dir && manifest->isVisible() && manifest->isReadOnly(),"missing committed manifest");
        const auto path=dir->u8string();
        const auto body=manifest->getText();
        check(body.endsWith(String::fromUTF8(reinterpret_cast<const char*>(path.data()),int(path.size()))) &&
              body.contains(String::fromUTF8("已保存 · WAV 24-bit · 48000 Hz · ")+String(frames)+String::fromUTF8(" 帧")),
              "wrong committed destination, sample rate or duration");
        constexpr std::array<const char*,4> wav{"raw.wav","dry.wav","wet.wav","mix.wav"};
        for(unsigned i=0;i<wav.size();++i) {
            const bool selected=(mask & (1u<<i))!=0;
            check(body.contains(wav[i])==selected && fs::is_regular_file(*dir/wav[i])==selected,
                  "manifest does not match published WAVs");
            if(selected) check(body.contains(String(wav[i])+String::fromUTF8(i<2?" · 单声道":" · 双声道")),
                               "wrong channel count");
        }
    };
    const auto neutral=status->findColour(Label::textColourId);
    const auto root=fs::canonical(directory);
    constexpr unsigned n=128, hz=48000;
    constexpr rec::Tracks all{true,true,true,true};
    std::array<float,n> raw{},dry{},wetL{},wetR{},mixL{},mixR{},outL{},outR{};
    raw[0]=1; raw[1]=-1; // exact full scale is not over-range
    dry[0]=dry[1]=-1.2f;
    wetL[0]=wetR[0]=wetR[1]=1.1f;
    mixL[0]=mixL[1]=mixR[0]=mixR[1]=-2;
    auto stamp=(std::uint64_t{1}<<35)+19;
    rack::Id id=1;
    auto connect=[&] {
        check(owner.adoptQuiescent({{id,hz,n,rack::Clock::commonCallback,true,
                                     {true,false},{true,false}},true,true}),"lease");
    };
    auto block=[&] {
        const routing::GraphBlock b{stamp,n,{{},{},{},wetL,wetR,raw},dry,{mixL,mixR}};
        check(owner.render(id,b,{{outL,outR},{}}).usable(),"render");
        stamp+=n;
        owner.service();
    };
    auto close=[&] {
        check(owner.invalidate(id) && owner.closed(id,rack::CloseReceipt::closedAndDrained),"close");
        panel.refresh();
    };
    auto cleared=[&](OutputNotice expected) {
        panel.refresh();
        const auto s=port.snapshot();
        check(s.notice==expected && s.elapsedFrames==0 && !owner.publishedTake() &&
              s.clippedSamples==std::array<std::uint64_t,4>{} && s.savedDirectory.isEmpty() &&
              !(s.savedTracks.raw || s.savedTracks.dry || s.savedTracks.wet || s.savedTracks.mix) &&
              (expected==OutputNotice::ready ? manifest->getText().contains(String::fromUTF8("仅预览"))
                                             : manifest->isEmpty() && !manifest->isVisible()) &&
              !status->getText().contains(String::fromUTF8("削波")) &&
              status->getDescription()==status->getText() && status->getTooltip()==status->getText(),
              "stale status or clipping counts");
    };
    connect();
    check(owner.postStart(id,root,all),"start");
    owner.service();
    raw[2]=1.5f;
    block();
    raw[2]=0;
    dry.fill(0); wetL.fill(0); wetR.fill(0); mixL.fill(0); mixR.fill(0);
    for(unsigned i=1;i<hz/n;++i) block();
    port.stopRecording(); owner.service(); panel.refresh();
    check(time->getText()=="00:01" && !owner.publishedTake() && manifest->isEmpty(),
          "stopping clock or early commit");
    block(); panel.refresh();
    const auto warning=String::fromUTF8("分轨已保存 · 削波采样：原始干声 1，对齐干声 2，湿声 3，混音 4");
    check(owner.publishedTake() && port.snapshot().clippedSamples==std::array<std::uint64_t,4>{1,2,3,4}
          && status->getText()==warning && status->getTooltip()==warning &&
          status->getDescription()==warning && status->findColour(Label::textColourId)!=neutral,
          "committed clipping warning");
    savedFiles(15,hz);
    const auto original=manifest->getText();
    check(original.contains(String::fromUTF8("削波采样 4")),"missing clip counts");
    manifest->setHighlightedRegion({0,4});
    dryButton->setToggleState(false,dontSendNotification);
    panel.refresh();
    check(manifest->getText()==original && manifest->getHighlightedRegion().getLength()==4,
          "preview controls or poll changed the committed manifest/selection");
    close();
    check(!owner.view().ready && owner.view().rate==0 && time->getText()=="00:01" &&
          status->getText()==warning && manifest->getText()==original,"closing lost saved receipt");
    ++id; connect(); cleared(OutputNotice::ready);
    check(owner.postStart(id,root,all),"invalid audio start");
    owner.service();
    raw[2]=2; mixL[0]=std::numeric_limits<float>::quiet_NaN();
    block(); block();
    cleared(OutputNotice::invalidAudio);
    raw[2]=0; mixL[0]=2; // clipped but not selected in the following take
    check(owner.postStart(id,root,{true,false,false,false}),"clean start");
    owner.service(); block(); port.stopRecording(); owner.service(); block(); panel.refresh();
    check(owner.publishedTake() && status->getText()==String::fromUTF8("分轨已保存") &&
          status->findColour(Label::textColourId)==neutral,"false clipping");
    savedFiles(1,n);
    check(!manifest->getText().contains(String::fromUTF8("削波采样")),"stale manifest counts");
    check(owner.postStart(id,root,all) && owner.postStop(id),"cancel before service");
    owner.service(); cleared(OutputNotice::noFrames);
    check(owner.postStart(id,root,all),"new start");
    owner.service(); block(); port.stopRecording(); owner.service(); block(); panel.refresh();
    check(status->getText()==String::fromUTF8("分轨已保存 · 削波采样：混音 1"),"wrong stem");
    check(owner.postStart(id,root,all),"queued start");
    cleared(OutputNotice::queued);
    close(); cleared(OutputNotice::captureLost);

    // Exercise the real bridge's queued one-take checkpoint intent separately
    // from the integration fixture's mouse and exact RIFF/PCM checks.
    const auto extra=root/"opt-in";
    check(fs::create_directory(extra),"isolated checkpoint root");
    ++id; connect();
    check(!owner.postStart(id-1,extra,all,true) && fs::is_empty(extra),"old epoch did not authorize checkpoint");
    const auto optedFirst=stamp;
    check(owner.postStart(id,extra,all,true),"real bridge opt-in");
    owner.service();
    block();
    port.stopRecording(); owner.service(); block();
    const auto checkpointed=owner.publishedTake();
    check(checkpointed && checkpointed->parent_path()==extra,"unexpected checkpointed destination");
    std::ifstream contents(*checkpointed/rec::recovery::checkpointName,std::ios::binary);
    const std::string sealed{std::istreambuf_iterator<char>(contents),{}};
    check(sealed.find("\nfirst "+std::to_string(optedFirst)+"\nframes 128\n")!=std::string::npos,
          "real bridge did not transfer source-clock origin");
    contents.close();
    check(owner.postStart(id,extra,{true,false,false,false}),"following default take");
    owner.service(); block(); port.stopRecording(); owner.service(); block();
    const auto defaultTake=owner.publishedTake();
    check(defaultTake && *defaultTake!=*checkpointed &&
          !fs::exists(*defaultTake/rec::recovery::checkpointName),"opt-in leaked to following take");
    const auto alternate=extra/fs::path(u8"分轨 02");
    check(fs::create_directory(alternate) &&
          owner.postStart(id,alternate,{false,true,false,true}),"alternate destination");
    owner.service(); block(); port.stopRecording(); owner.service(); block(); panel.refresh();
    savedFiles(10,n);
    check(manifest->getText().contains(String::fromUTF8("分轨 02")),"lost Unicode path");
    check(owner.postStart(id,extra/"absent",all),"start with missing root");
    owner.service(); cleared(OutputNotice::directoryUnavailable);
    check(status->getText()==String::fromUTF8("上次保存目录不可用 · 未保存") &&
          fs::is_directory(*defaultTake) && !fs::exists(extra/"absent"),"unusable path or prior take changed");
    close();
    std::cout<<"PASS manifest: unarmed preview, four/raw-only/dry+mix, Unicode path, read-only selection, stale suppression"<<std::endl;
    std::cout<<"PASS receipt: PCM24 clipping, stop and close duration, writer failure, "
                "selected tracks only, cancellation, queued disconnect, bridge checkpoint intent"<<std::endl;
}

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
                note==OutputNotice::saved?lastFrames_:elapsed_.load(),hz,"Fixture folder",{},true,route?epoch_:0,{}, {},
                desktop::TakeRouteEvidence{route,true,false}};
    }
    void selectFolder() override {} // Destination set by the explicit fixture argument only.
    void record(rec::Tracks chosen,rack::Id checkpointEpoch) override {
        if (!ready_ || !graph_.canSubmit(epoch_) || (checkpointEpoch && checkpointEpoch!=epoch_)) return;
        const auto next=directory_/("take-"+std::to_string(++takeSequence_));
        const auto reply=graph_.requestTake(epoch_,next,chosen,checkpointEpoch!=0);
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
        const auto checkpoint=dynamic_cast<TextButton*>(panel_.findChildWithID("take.checkpoint"));
        const auto* focus=Component::getCurrentlyFocusedComponent();
        const auto selected=[&](int i) {
            const auto* b=dynamic_cast<TextButton*>(panel_.findChildWithID("take.track."+String(i)));
            return b && b->getToggleState()?1:0;
        };
        String ln="ready="+String(s.canRecord?1:0)+" record="+String(action && action->isEnabled()?1:0)
            +" checkpoint="+String(checkpoint && checkpoint->isEnabled()?1:0)
            +":"+String(checkpoint && checkpoint->getToggleState()?1:0)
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
            if(args[1]=="--receipts") {routeCheck(); receiptCheck(p); quit(); return;}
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
