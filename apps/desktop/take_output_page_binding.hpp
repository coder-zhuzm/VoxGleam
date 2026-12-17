#pragma once
#include "apps/desktop/take_output_panel.hpp"
#include "core/routing/output_page_projection.hpp"

namespace desktop {

namespace outputPage=voxgleam::routing::output_page;

// This wrapper reuses the already built Record/Output view. Default template
// offers a read-only observation pane with no action sink. Only an isolated
// fixture target may opt into <true> and pass an explicitly entered fake
// mailbox. This type cannot take a native owner, shell, or real recorder.
template<bool AllowFixture=false>
class TakeOutputPageBinding final : private TakeOutputPort, public juce::Component {
public:
    TakeOutputPageBinding() { init(); }
    TakeOutputPageBinding(outputPage::FixtureOwner& fake,bool explicitlyOpened) requires(AllowFixture)
        : controller_(fake,explicitlyOpened) { init(); }

    void publishObservation(outputPage::Observation observed) {
        controller_.observed(observed);
        sync();
    }
    // Owner/fixture snapshot polling belongs to the Workbench message thread.
    void sync() {
        shown_=controller_.view();
        panel_.setEnabled(shown_.synthetic);
        panel_.refresh();
        routeText_.setText((shown_.synthetic?text("合成实验 · 不连接设备　"):text("只读 · 不连接设备　"))+
                           externalText(shown_.external),juce::dontSendNotification);
        using Raw=outputPage::RawState;
        juce::String raw;
        switch(shown_.raw) {
            case Raw::pinned: raw=text("原始单声道干声已选入本次录音，等待写入确认"); break;
            case Raw::preserved: raw=text("原始单声道干声已随本次分轨保存"); break;
            case Raw::notCommitted: raw=text("本次原始干声未提交"); break;
            default: raw=text("原始干声未选入或暂无录音"); break;
        }
        if(shown_.seen.take.state==outputPage::TakeState::failed && shown_.seen.take.writer==takeRecording::TakeStatus::queueFull)
            raw=text("写入队列满 · ")+raw;
        if(shown_.external==outputPage::OutputHealth::priming || shown_.external==outputPage::OutputHealth::rendering) {
            const auto& q=shown_.seen.external.transport.queue;
            raw+=text("　外部 FIFO ")+juce::String(q.buffered)+text(" 帧 · 校正 ")+
                 juce::String(q.correctionPpm)+text(" ppm（不是延时）");
        }
        if(shown_.synthetic) raw=text("合成回执：")+raw;
        rawText_.setText(raw,juce::dontSendNotification);
    }
    void resized() override {
        auto r=getLocalBounds();
        rawText_.setBounds(r.removeFromBottom(21).reduced(12,0));
        routeText_.setBounds(r.removeFromBottom(22).reduced(12,0));
        panel_.setBounds(r);
    }
    void paint(juce::Graphics& g) override {g.fillAll(juce::Colour::fromRGB(20,27,30));}

private:
    static juce::String text(const char* s) {return juce::String::fromUTF8(s);}
    static juce::String externalText(outputPage::OutputHealth h) {
        using H=outputPage::OutputHealth;
        switch(h) {
            case H::preparing: return text("外部输出：准备中");
            case H::readyMuted: return text("外部输出：已准备，静音");
            case H::priming: return text("外部输出：正在缓冲，静音");
            case H::rendering: return text("外部输出：正在生成音频");
            case H::disconnected: return text("外部输出：目标已断开");
            case H::badFormat: return text("外部输出：确认格式不匹配");
            case H::unverified: return text("外部输出：身份／时钟／格式尚未确认");
            case H::badClock: return text("外部输出：设备时钟跳变");
            case H::overflow: return text("外部输出：缓冲溢出");
            case H::underflow: return text("外部输出：缓冲欠载");
            case H::sourceLost: return text("外部输出：源授权或信号已失效");
            case H::badBlock: return text("外部输出：无效音频块");
            case H::awaitingDrain: return text("外部输出：等待完全关闭");
            case H::stopped: return text("外部输出：已停止");
            default: return text("外部输出：未准备");
        }
    }
    static OutputNotice takeNotice(const outputPage::View& v) noexcept {
        using S=outputPage::TakeState;
        switch(v.seen.take.state) {
            case S::idle: return outputPage::rateReady(v.seen.local)?OutputNotice::ready:OutputNotice::unavailable;
            case S::queued: return v.mayStop || !v.synthetic?OutputNotice::queued:OutputNotice::stopping;
            case S::recording: return v.mayStop || !v.synthetic?OutputNotice::recording:OutputNotice::stopping;
            case S::stopping: return OutputNotice::stopping;
            case S::writing: return OutputNotice::writing;
            case S::saved: return OutputNotice::saved;
            case S::noFrames: return OutputNotice::noFrames;
            default: break;
        }
        using W=takeRecording::TakeStatus;
        switch(v.seen.take.writer) {
            case W::queueFull: return OutputNotice::queueFull;
            case W::frameGap: return OutputNotice::frameGap;
            case W::nonFinite: case W::invalidBlock: return OutputNotice::invalidAudio;
            case W::cancelled: return OutputNotice::captureLost;
            case W::destinationExists: return OutputNotice::targetExists;
            case W::noFrames: return OutputNotice::noFrames;
            default: return OutputNotice::writeFailed;
        }
    }
    void init() {
        addAndMakeVisible(panel_);
        for(auto* label:{&routeText_,&rawText_}) {
            addAndMakeVisible(*label);
            label->setColour(juce::Label::textColourId,juce::Colour::fromRGB(168,187,192));
            label->setFont(juce::Font(juce::FontOptions(12.f)));
            label->setMinimumHorizontalScale(.85f);
        }
        routeText_.setComponentID("take.output-status");
        rawText_.setComponentID("take.raw-status");
        sync();
    }
    TakePanelSnapshot snapshot() const override {
        const auto& v=shown_;
        // The disabled regular pane can still show last reported meters, but
        // none of its controls can reach an action sink independently of UI.
        const auto pairs=v.synthetic?takeRouting::Pairs{v.monitorReady,v.streamReady}
           :takeRouting::Pairs{outputPage::rateReady(v.seen.local)&&v.seen.local.monitorReady,
                               outputPage::allowsOutput(v.external)};
        return {v.synthetic,v.mayRecord,v.mayChooseFolder,pairs,v.controls,v.monitor,v.stream,
                takeNotice(v),v.seen.take.frames,v.seen.local.rate,
                v.seen.local.folderChosen?(v.synthetic?text("合成目录"):text("目录已选择")):juce::String{},
                {},false,0,{},{},TakeRouteEvidence{
                    outputPage::rateReady(v.seen.local),v.seen.local.folderChosen,false,!v.synthetic}};
    }
    void selectFolder() override { if(controller_.folder(shown_)) sync(); }
    void record(takeRecording::Tracks tracks,voxgleam::rack::Id checkpointEpoch) override {
        if(!checkpointEpoch && controller_.record(shown_,tracks)) sync();
    }
    void stopRecording() override {if(controller_.stop(shown_)) sync();}
    void updateBuses(takeRouting::DualControls c) override {if(controller_.mix(shown_,c)) sync();}

    outputPage::Controller<AllowFixture> controller_;
    outputPage::View shown_{};
    TakeOutputPanel panel_{*this};
    juce::Label routeText_,rawText_;
};
} // namespace desktop
