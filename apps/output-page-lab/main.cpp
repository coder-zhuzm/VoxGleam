#include "apps/desktop/take_output_page_binding.hpp"
#include "apps/output-page-lab/simulation.hpp"
#include <exception>
#include <functional>
#include <iostream>
#include <memory>
#include <optional>
#include <tuple>
#include <utility>

namespace {
using namespace juce;
namespace lab=voxgleam::output_lab;
namespace page=voxgleam::routing::output_page;
String text(const char* s) { return String::fromUTF8(s); }

class Workbench final : public Component, private Timer {
public:
    explicit Workbench(bool trace) : trace_(trace) {
        addAndMakeVisible(passive_);
        label(hint_,text("只读状态　·　合成实验独占此窗口，不连接音频设备"),11.f);
        action(enter_,"lab.enter",text("进入合成实验"),[this] {
            if(sim_) leave(); else enter();
        });
        action(target_,"lab.prepare",text("准备虚拟目标"),[this] {
            if(sim_) {sim_->prepareTarget(); refresh();}
        });
        action(drop_,"lab.disconnect",text("目标断开"),[this] {
            if(sim_) {sim_->disconnectTarget(); refresh();}
        });
        action(format_,"lab.format",text("格式不匹配"),[this] {
            if(sim_) {sim_->injectFormatFailure(); refresh();}
        });
        action(clock_,"lab.clock",text("外部时钟跳变"),[this] {
            if(sim_) sim_->injectClockJump();
        });
        label(receipt_,{},12.f);
        receipt_.setComponentID("lab.receipt");
        updateControls();
        setSize(775,374);
    }
    ~Workbench() override {
        stopTimer();
        active_.reset();
        sim_.reset();
    }
    void resized() override {
        auto area=getLocalBounds();
        auto row=area.removeFromTop(39).reduced(12,5);
        enter_.setBounds(row.removeFromLeft(145).reduced(0,1));
        if(sim_) {
            target_.setBounds(row.removeFromLeft(124).reduced(3,1));
            drop_.setBounds(row.removeFromLeft(95).reduced(3,1));
            format_.setBounds(row.removeFromLeft(105).reduced(3,1));
            clock_.setBounds(row.removeFromLeft(120).reduced(3,1));
            hint_.setBounds(row.reduced(5,0));
        } else hint_.setBounds(row.reduced(9,0));
        receipt_.setBounds(area.removeFromBottom(26).reduced(12,0));
        passive_.setBounds(area);
        if(active_) active_->setBounds(area);
    }
    void paint(Graphics& g) override { g.fillAll(Colour::fromRGB(13,21,24)); }

private:
    using PublishedState=std::tuple<page::TakeState,page::OutputHealth,page::RawState,bool,bool,std::uint64_t>;
    void enter() {
        // A specific button click, not startup/arguments/saved workspace.
        if(sim_) return;
        try {
            sim_=std::make_unique<lab::Simulation>();
            active_=std::make_unique<desktop::TakeOutputPageBinding<true>>(sim_->mailbox(),true);
            addAndMakeVisible(*active_);
            passive_.setVisible(false);
            receipt_.setText(text("先选择合成目录再录音；准备虚拟目标后，仍需单独启用推流。"),dontSendNotification);
            hint_.setText(text("仅软件"),dontSendNotification);
            updateControls();
            resized();
            startTimerHz(25);
        } catch(const std::exception&) {
            active_.reset();
            sim_.reset();
            passive_.setVisible(true);
            receipt_.setText(text("合成实验未启动，未打开任何设备"),dontSendNotification);
            updateControls();
        }
    }
    void leave() {
        stopTimer();
        active_.reset();
        sim_.reset();
        last_.reset();
        passive_.setVisible(true);
        hint_.setText(text("只读状态　·　合成实验独占此窗口，不连接音频设备"),dontSendNotification);
        receipt_.setText(text("已退出；仅本窗口创建的临时合成素材已清理。"),dontSendNotification);
        updateControls();
        resized();
    }
    void refresh() {
        if(!sim_ || !active_) return;
        active_->sync();
        const auto view=page::project(sim_->mailbox().view(),true);
        updateControls();
        if(sim_->locationFailed())
            receipt_.setText(text("无法创建本窗口的合成目录。未开始录音。"),dontSendNotification);
        else if(!sim_->lastVerifiedPath().empty() && view.seen.take.state==page::TakeState::saved)
            receipt_.setText(text("临时合成分轨　·　")+
                             String(sim_->lastVerifiedPath().filename().string())+text("　·　")+
                             String(static_cast<juce::uint64>(view.seen.take.frames))+text(" 帧"),
                             dontSendNotification);
        else if(view.seen.local.folderChosen)
            receipt_.setText(text("合成 WAV 保留在本窗口临时目录，退出后清理。没有真实输入或推流。"),
                             dontSendNotification);
        const auto counts=view.seen.take.state==page::TakeState::saved?view.seen.take.frames:0;
        const auto marker=PublishedState{view.seen.take.state,view.external,view.raw,
                                         view.controls.monitor.enabled,view.controls.stream.enabled,counts};
        if(trace_ && last_!=marker) {
            last_=marker;
            std::cout<<"synthetic=1 take="<<int(view.seen.take.state)
                     <<" external="<<int(view.external)<<" raw="<<int(view.raw)
                     <<" monitor="<<view.controls.monitor.enabled<<" stream="<<view.controls.stream.enabled
                     <<" frames="<<counts<<std::endl;
        }
    }
    void timerCallback() override {
        if(!sim_) return;
        try {sim_->step(); refresh();}
        catch(const std::exception&) {
            leave();
            receipt_.setText(text("软件模拟停止。没有启动设备，也没有发布未确认的录音。"),dontSendNotification);
        }
    }
    void updateControls() {
        const bool enabled=bool(sim_);
        enter_.setButtonText(enabled?text("退出实验并清理"):text("进入合成实验"));
        for(auto* b:{&target_,&drop_,&format_,&clock_}) b->setVisible(enabled);
        target_.setEnabled(enabled && sim_->sourceReady() && !sim_->targetReady());
        drop_.setEnabled(enabled && sim_->targetReady());
        format_.setEnabled(enabled);
        clock_.setEnabled(enabled && sim_->sending());
    }
    void action(TextButton& b,const char* id,String caption,std::function<void()> cb) {
        addAndMakeVisible(b);
        b.setComponentID(id);
        b.setTitle(caption);
        b.setButtonText(caption);
        b.setColour(TextButton::buttonColourId,Colour::fromRGB(47,69,73));
        b.setColour(TextButton::textColourOffId,Colour::fromRGB(235,242,241));
        b.onClick=std::move(cb);
    }
    void label(Label& l,String s,float pt) {
        addAndMakeVisible(l);
        l.setText(s,dontSendNotification);
        l.setFont(Font(FontOptions(pt)));
        l.setMinimumHorizontalScale(.85f);
        l.setColour(Label::textColourId,Colour::fromRGB(168,187,192));
    }
    bool trace_{};
    std::unique_ptr<lab::Simulation> sim_;
    desktop::TakeOutputPageBinding<> passive_;
    std::unique_ptr<desktop::TakeOutputPageBinding<true>> active_;
    TextButton enter_,target_,drop_,format_,clock_;
    Label hint_,receipt_;
    std::optional<PublishedState> last_;
};

class Window final : public DocumentWindow {
public:
    explicit Window(bool trace) : DocumentWindow("VoxGleam software output lab",Colours::black,closeButton) {
        setUsingNativeTitleBar(false);
        setResizable(true,false);
        setResizeLimits(650,396,1250,650);
        setContentOwned(new Workbench(trace),true);
        centreWithSize(780,408);
        setVisible(true);
    }
    void closeButtonPressed() override {JUCEApplication::getInstance()->systemRequestedQuit();}
};

class App final : public JUCEApplication {
public:
    const String getApplicationName() override {return "VoxGleam Software Output Lab";}
    const String getApplicationVersion() override {return "1";}
    void initialise(const String&) override {
        // This only affects console logging. There is deliberately no CLI
        // flag, preference or saved scene that enters the experiment.
        const bool trace=getCommandLineParameterArray().contains("--trace-fixture");
        window_=std::make_unique<Window>(trace);
    }
    void shutdown() override {window_.reset();}
private:
    std::unique_ptr<Window> window_;
};
}
START_JUCE_APPLICATION(App)
