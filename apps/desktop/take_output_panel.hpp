#pragma once
#include "core/routing/take_graph.hpp"
#include <juce_gui_basics/juce_gui_basics.h>
#include <array>
#include <functional>
#include <utility>

namespace desktop {
namespace takeRouting=voxgleam::routing;
namespace takeRecording=voxgleam::recording;

enum class OutputNotice {
    unavailable, ready, queued, recording, stopping, writing, saved,
    captureLost, frameGap, queueFull, writeFailed, invalidAudio, noFrames, targetExists, rejected
};
struct TakePanelSnapshot {
    bool synthetic{}, canRecord{}, canChooseFolder{};
    takeRouting::Pairs pairs;
    takeRouting::DualControls controls;
    takeRouting::BusMeter monitor, broadcast;
    OutputNotice notice{OutputNotice::unavailable};
    std::uint64_t elapsedFrames{};
    unsigned rate{};
    juce::String folder;
    std::array<std::uint64_t,4> clippedSamples{}; // saved PCM24: raw, dry, wet, mix
    bool checkpointAvailable{};
    voxgleam::rack::Id checkpointEpoch{}; // exact lease supplying the opt-in
    takeRecording::Tracks savedTracks{};
    juce::String savedDirectory{}; // committed take, not the next recording root
};

// Message-thread port. Implementations translate fresh explicit intents to
// an owner API; never mutate Engine, callback or device state directly. Display
// readiness is advisory: the owner must independently validate the exact epoch
// before starting the writer, submitting to an output, or applying an intent.
class TakeOutputPort {
public:
    virtual ~TakeOutputPort() = default;
    [[nodiscard]] virtual TakePanelSnapshot snapshot() const = 0;
    virtual void selectFolder() = 0;
    virtual void record(takeRecording::Tracks,voxgleam::rack::Id checkpointEpoch) = 0;
    virtual void stopRecording() = 0;
    virtual void updateBuses(takeRouting::DualControls) = 0;
};

class TakeOutputPanel final : public juce::Component {
public:
    explicit TakeOutputPanel(TakeOutputPort& port) : port_(port) {
        using namespace juce;
        setOpaque(true);
        setTitle(t("录音与输出"));
        setFocusContainerType(FocusContainerType::keyboardFocusContainer);
        label(title_,t("录音与输出"),paper_,16,true);
        label(mode_,{},muted_,12); mode_.setJustificationType(Justification::centredRight);
        label(route_,{},muted_,12);
        label(leaf_,{},muted_,12);
        label(clock_,{},paper_,18,true);
        clock_.setComponentID("take.clock");
        clock_.setJustificationType(Justification::centredRight);
        label(status_,{},paper_,13); status_.setComponentID("take.status");
        label(tapLabel_,t("分轨 / WAV 24-bit"),muted_,12);
        button(folder_,t("目录"),"take.folder",[this]{port_.selectFolder(); refresh();});
        button(record_,t("录音"),"take.record",[this]{act();});
        record_.setColour(TextButton::buttonColourId,juce::Colour::fromRGB(102,47,53));
        button(checkpoint_,t("中断恢复 · 本次额外写盘"),"take.checkpoint",[this]{
            const auto snap=port_.snapshot();
            armedCheckpoint_=checkpoint_.getToggleState() && mayChooseCheckpoint(snap)?snap.checkpointEpoch:0;
            refresh();
        },true);
        checkpoint_.setDescription(t("仅对下一次录音生效。写盘线程定期保存已完成片段的检查点，增加磁盘写入；不保证完整或断电恢复。"));
        checkpoint_.setTooltip(checkpoint_.getDescription());

        for (unsigned i=0;i<tracks_.size();++i) {
            button(tracks_[i],trackNames_[i],"take.track."+String(int(i)),[this]{refresh();},true);
            tracks_[i].setToggleState(i==0,dontSendNotification);
            tracks_[i].setDescription(trackDetail(i));
            tracks_[i].setTooltip(trackDetail(i));
        }
        addChildComponent(manifest_);
        manifest_.setComponentID("take.manifest");
        manifest_.setMultiLine(true,true);
        manifest_.setReadOnly(true);
        manifest_.setFont(Font(FontOptions(14.f)));
        manifest_.setColour(TextEditor::backgroundColourId,well_);
        manifest_.setColour(TextEditor::textColourId,paper_);
        manifest_.setColour(TextEditor::outlineColourId,rail_);
        manifest_.setColour(TextEditor::focusedOutlineColourId,accent_);
        manifest_.setExplicitFocusOrder(++focus_);
        bus(monitor_,t("监听"),"take.monitor");
        button(hear_,t("耳返人声"),"take.ear",[this]{sendControls();},true);
        bus(broadcast_,t("推流"),"take.broadcast");
        refresh();
    }

    // Called from a message-thread poll or a posted owner notification.
    void refresh() {
        using namespace juce;
        const auto s=port_.snapshot();
        mode_.setText(s.synthetic?t("合成回归 / OFFLINE"):t("本地分轨"),dontSendNotification);
        const bool inTake=isBusy(s.notice);
        const bool canStart=s.canRecord && anyTrack();
        const bool canStop=s.notice==OutputNotice::queued || s.notice==OutputNotice::recording;
        // Keep the transport focus stable: the same button becomes Stop.
        record_.setButtonText(inTake?t("停止"):t("录音"));
        record_.setTitle(inTake?t("停止录音"):t("开始录音"));
        record_.setEnabled(canStop || (!inTake && canStart));
        folder_.setEnabled(!inTake && s.canChooseFolder);
        for(auto& selected:tracks_) selected.setEnabled(!inTake);
        checkpoint_.setVisible(s.checkpointAvailable);
        checkpoint_.setEnabled(mayChooseCheckpoint(s));
        if(!checkpoint_.isEnabled() || armedCheckpoint_!=s.checkpointEpoch) armedCheckpoint_=0;
        checkpoint_.setToggleState(armedCheckpoint_!=0,dontSendNotification);
        setBus(monitor_,s.pairs.monitor,s.controls.monitor,s.monitor);
        setBus(broadcast_,s.pairs.stream,s.controls.stream,s.broadcast);
        hear_.setEnabled(s.pairs.monitor && s.controls.monitor.enabled);
        hear_.setToggleState(hear_.isEnabled() && s.controls.monitorVoice,dontSendNotification);
        clock_.setText(elapsed(s.elapsedFrames,s.rate),dontSendNotification);
        leaf_.setText(s.folder.isEmpty()?t("未选目录"):s.folder,dontSendNotification);
        route_.setText(s.canRecord?t("采集已准备"):t("采集未准备"),dontSendNotification);
        route_.setColour(Label::textColourId,s.canRecord?accent_:muted_);
        showStatus(s);
        showManifest(s);
    }

    void paint(juce::Graphics& g) override {
        g.fillAll(back_);
        g.setColour(rail_);
        for(int y:{36,132,172,215}) g.drawHorizontalLine(y,12.f,float(getWidth()-12));
    }
    void visibilityChanged() override {
        if(!isShowing()) {
            armedCheckpoint_=0;
            checkpoint_.setToggleState(false,juce::dontSendNotification);
        }
    }
    void resized() override {
        auto r=getLocalBounds().reduced(12,0);
        auto heading=r.removeFromTop(36);
        mode_.setBounds(heading.removeFromRight(170));
        checkpoint_.setBounds(heading.removeFromRight(171).reduced(4,5));
        title_.setBounds(heading);
        placeBus(monitor_,r.removeFromTop(48),true);
        placeBus(broadcast_,r.removeFromTop(48),false);
        auto stems=r.removeFromTop(40).reduced(0,5);
        tapLabel_.setBounds(stems.removeFromLeft(132));
        const auto w=stems.getWidth()/4;
        for(auto& track:tracks_) track.setBounds(stems.removeFromLeft(w).reduced(3,2));
        auto row=r.removeFromTop(43).reduced(0,5);
        record_.setBounds(row.removeFromLeft(84).reduced(0,1));
        row.removeFromLeft(10);
        clock_.setBounds(row.removeFromRight(106));
        folder_.setBounds(row.removeFromRight(50).reduced(0,2));
        leaf_.setBounds(row.reduced(3,0));
        auto message=r.removeFromTop(36);
        route_.setBounds(message.removeFromLeft(98));
        status_.setBounds(message);
        manifest_.setBounds(r.removeFromTop(154).withTrimmedBottom(4));
        manifest_.setVisible(manifest_.getHeight()>=44 && !manifest_.isEmpty());
    }

private:
    class KeyButton final : public juce::TextButton {
    public:
        bool keyPressed(const juce::KeyPress& key) override {
            if(isEnabled() && key.isKeyCode(juce::KeyPress::spaceKey)) {
                triggerClick();
                return true;
            }
            return juce::TextButton::keyPressed(key);
        }
    };
    class Meter final : public juce::Component {
    public:
        void change(takeRouting::BusMeter next) {
            if (v_.active==next.active && v_.peak==next.peak && v_.limited==next.limited) return;
            v_=next;
            repaint();
        }
        void paint(juce::Graphics& g) override {
            using namespace juce;
            const auto x=getLocalBounds().toFloat();
            const auto meter=x.withTrimmedRight(50).reduced(2.f,7.f);
            g.setColour(well_);
            g.fillRect(meter);
            const float peak=std::isfinite(v_.peak)?std::clamp(v_.peak,0.f,1.f):0.f;
            const float db=peak>0?20.f*std::log10(peak):-60.f;
            g.setColour(v_.limited?alert_:accent_);
            g.fillRect(meter.withWidth(meter.getWidth()*std::clamp((db+60.f)/60.f,0.f,1.f)));
            g.setColour(rail_);
            for(float f:{.25f,.5f,.75f}) g.drawVerticalLine(int(meter.getX()+f*meter.getWidth()),meter.getY(),meter.getBottom());
            g.setColour(v_.limited?alert_:muted_);
            g.setFont(11.f);
            g.drawText(v_.active && peak>0?String(db,1)+t(" dB"):t("—"),x.getSmallestIntegerContainer(),Justification::centredRight);
        }
    private:
        takeRouting::BusMeter v_;
    };
    struct BusRow {
        juce::Label name, ready;
        KeyButton on, mute;
        juce::Slider gain;
        Meter meter;
    };
    static inline const auto back_=juce::Colour::fromRGB(20,27,30);
    static inline const auto well_=juce::Colour::fromRGB(12,19,22);
    static inline const auto rail_=juce::Colour::fromRGB(53,70,74);
    static inline const auto paper_=juce::Colour::fromRGB(234,241,240);
    static inline const auto muted_=juce::Colour::fromRGB(168,187,192);
    static inline const auto accent_=juce::Colour::fromRGB(171,232,167);
    static inline const auto alert_=juce::Colour::fromRGB(255,150,135);
    static juce::String t(const char* utf8) {return juce::String::fromUTF8(utf8);}
    const std::array<juce::String,4> trackNames_{t("原始干声"),t("对齐干声"),t("湿声"),t("混音")};

    static juce::String trackDetail(unsigned i) {
        constexpr std::array<const char*,4> spec{
            "raw.wav · 单声道 · 未处理输入","dry.wav · 单声道 · 延迟对齐",
            "wet.wav · 双声道 · 效果返回","mix.wav · 双声道 · 监听控制前"};
        return t(spec[i]);
    }
    void showManifest(const TakePanelSnapshot& s) {
        // A preview is never evidence of publication. In particular, no
        // synthetic owner, failed or in-flight take can inherit the last path.
        const bool preview=!s.synthetic && (s.notice==OutputNotice::ready || s.notice==OutputNotice::unavailable);
        const bool saved=s.notice==OutputNotice::saved && s.elapsedFrames && s.rate &&
                         s.savedDirectory.isNotEmpty() && !s.synthetic;
        juce::String body;
        if(preview || saved) {
            const auto& a=s.savedTracks;
            const std::array<bool,4> written{a.raw,a.dry,a.wet,a.mix};
            for(unsigned i=0;i<tracks_.size();++i) {
                if(!(saved?written[i]:pressed(tracks_[i]))) continue;
                body+="\n"+trackNames_[i]+t("    ")+trackDetail(i);
                if(saved && s.clippedSamples[i]) body+=t(" · 削波采样 ")+juce::String(s.clippedSamples[i]);
            }
            if(body.isNotEmpty()) {
                if(saved) body=t("已保存 · WAV 24-bit · ")+juce::String(s.rate)+" Hz · "+
                    juce::String(s.elapsedFrames)+t(" 帧")+body+t("\n目录    ")+s.savedDirectory;
                else body=t("已选分轨 · 仅预览")+body;
            }
        }
        // Keep selection, scroll offset and keyboard copy intact on timer polls.
        if(body==manifest_.getText()) return;
        manifest_.setTitle(saved?t("已保存的分轨清单"):t("所选分轨预览"));
        manifest_.setText(body,false);
        manifest_.setCaretPosition(0);
        manifest_.setVisible(body.isNotEmpty() && manifest_.getHeight()>=44);
    }

    void showStatus(const TakePanelSnapshot& s) {
        // Report only the committed writer counts, not the live bus limiter
        // or the editable track selection for the user's next take.
        const auto line=notice(s.notice,!anyTrack());
        juce::String detail,tracks;
        if(s.notice==OutputNotice::saved) {
            for(unsigned i=0;i<s.clippedSamples.size();++i) {
                if(!s.clippedSamples[i]) continue;
                detail+=(detail.isEmpty()?t(" · 削波采样："):t("，"))+trackNames_[i]+
                        " "+juce::String(s.clippedSamples[i]);
                tracks+=(tracks.isEmpty()?t(" · 削波："):t("、"))+trackNames_[i];
            }
        }
        const auto full=line+detail;
        // Long multi-track counts must not push the affected stem names off screen.
        status_.setText(full.length()>38?line+tracks:full,juce::dontSendNotification);
        status_.setDescription(full);
        status_.setTooltip(full);
        status_.setColour(juce::Label::textColourId,isFault(s.notice)||detail.isNotEmpty()?alert_:paper_);
    }

    static bool isBusy(OutputNotice n) noexcept {
        return n==OutputNotice::queued || n==OutputNotice::recording ||
               n==OutputNotice::stopping || n==OutputNotice::writing;
    }
    static bool isFault(OutputNotice n) noexcept {
        return n==OutputNotice::captureLost || n==OutputNotice::frameGap ||
               n==OutputNotice::queueFull || n==OutputNotice::writeFailed ||
               n==OutputNotice::invalidAudio || n==OutputNotice::targetExists ||
               n==OutputNotice::rejected;
    }
    static juce::String notice(OutputNotice n,bool empty) {
        switch(n) {
            case OutputNotice::unavailable: return t("路由未准备 · 不录音、不推流");
            case OutputNotice::ready: return empty?t("选择至少一条音轨"):t("等待开始");
            case OutputNotice::queued: return t("等待首个有效帧");
            case OutputNotice::recording: return t("录音中");
            case OutputNotice::stopping: return t("等待停止边界");
            case OutputNotice::writing: return t("正在写入分轨");
            case OutputNotice::saved: return t("分轨已保存");
            case OutputNotice::captureLost: return t("设备掉线 · 未保存");
            case OutputNotice::frameGap: return t("录音掉帧 · 未保存");
            case OutputNotice::queueFull: return t("写入队列满 · 未保存");
            case OutputNotice::writeFailed: return t("写盘失败 · 未保存");
            case OutputNotice::invalidAudio: return t("录音数据无效 · 未保存");
            case OutputNotice::noFrames: return t("没有录到有效帧");
            case OutputNotice::targetExists: return t("目标已存在 · 未覆盖");
            default: return t("录音未开始");
        }
    }
    static juce::String elapsed(std::uint64_t frames,unsigned rate) {
        const auto sec=rate?frames/rate:0;
        return juce::String(sec/60).paddedLeft('0',2)+":"+
               juce::String(sec%60).paddedLeft('0',2);
    }
    static bool pressed(const juce::TextButton& b) noexcept { return b.getToggleState(); }
    bool anyTrack() const noexcept {
        return std::ranges::any_of(tracks_,[](const auto& b){return pressed(b);});
    }
    bool mayChooseCheckpoint(const TakePanelSnapshot& s) const noexcept {
        return s.checkpointAvailable && s.checkpointEpoch && s.canRecord && anyTrack() && !isBusy(s.notice);
    }
    void act() {
        const auto s=port_.snapshot();
        if (s.notice==OutputNotice::queued || s.notice==OutputNotice::recording)
            port_.stopRecording();
        else if (s.canRecord && !isBusy(s.notice) && anyTrack()) {
            const auto epoch=std::exchange(armedCheckpoint_,0);
            // Never downgrade an armed attempt into an unprotected recording
            // if the exact lease became stale since the last visible refresh.
            if(!epoch || (mayChooseCheckpoint(s) && epoch==s.checkpointEpoch))
                port_.record({pressed(tracks_[0]),pressed(tracks_[1]),pressed(tracks_[2]),pressed(tracks_[3])},epoch);
        }
        refresh();
    }
    void sendControls() {
        const auto read=[](const BusRow& row) {
            return takeRouting::BusControls{pressed(row.on),pressed(row.mute),float(row.gain.getValue()/100.0)};
        };
        port_.updateBuses({read(monitor_),read(broadcast_),pressed(hear_)});
        refresh();
    }
    void label(juce::Label& item,const juce::String& name,juce::Colour c,float pt,bool bold=false) {
        using namespace juce;
        addAndMakeVisible(item);
        item.setText(name,dontSendNotification);
        item.setFont(Font(FontOptions(pt,bold?Font::bold:Font::plain)));
        item.setColour(Label::textColourId,c);
    }
    void button(juce::TextButton& b,const juce::String& caption,const juce::String& id,
                std::function<void()> action,bool toggle=false) {
        using namespace juce;
        addAndMakeVisible(b);
        b.setButtonText(caption); b.setTitle(caption); b.setComponentID(id);
        b.setExplicitFocusOrder(++focus_);
        b.setClickingTogglesState(toggle);
        b.setColour(TextButton::buttonColourId,rail_);
        b.setColour(TextButton::buttonOnColourId,accent_);
        b.setColour(TextButton::textColourOffId,paper_);
        b.setColour(TextButton::textColourOnId,well_);
        b.onClick=std::move(action);
    }
    void bus(BusRow& row,const juce::String& name,const juce::String& id) {
        using namespace juce;
        label(row.name,name,paper_,14,true);
        label(row.ready,{},muted_,11);
        button(row.on,t("启用"),id+".on",[this]{sendControls();},true);
        button(row.mute,t("静音"),id+".mute",[this]{sendControls();},true);
        row.on.setTitle(name+t("启用"));
        row.mute.setTitle(name+t("静音"));
        addAndMakeVisible(row.gain);
        row.gain.setTitle(name+t("输出增益"));
        row.gain.setComponentID(id+".gain");
        row.gain.setExplicitFocusOrder(++focus_);
        row.gain.setRange(0,200,1);
        row.gain.setValue(100,dontSendNotification);
        row.gain.setSliderStyle(Slider::LinearHorizontal);
        row.gain.setTextBoxStyle(Slider::TextBoxRight,false,43,22);
        row.gain.setTextValueSuffix("%");
        row.gain.setColour(Slider::trackColourId,accent_);
        row.gain.setColour(Slider::textBoxTextColourId,paper_);
        row.gain.onValueChange=[this]{sendControls();};
        addAndMakeVisible(row.meter);
        row.meter.setTitle(name+t("输出峰值"));
    }
    static void setBus(BusRow& row,bool ready,takeRouting::BusControls intended,takeRouting::BusMeter meter) {
        using namespace juce;
        row.ready.setText(ready?t("已准备"):t("不可用"),dontSendNotification);
        row.ready.setColour(Label::textColourId,ready?accent_:muted_);
        row.on.setToggleState(ready && intended.enabled,dontSendNotification);
        row.mute.setToggleState(ready && intended.mute,dontSendNotification);
        row.on.setEnabled(ready);
        row.mute.setEnabled(ready && intended.enabled);
        row.gain.setEnabled(ready && intended.enabled);
        if (!row.gain.isMouseButtonDown() && !row.gain.hasKeyboardFocus(true))
            row.gain.setValue(intended.gain*100,dontSendNotification);
        row.meter.change(ready?meter:takeRouting::BusMeter{});
    }
    void placeBus(BusRow& row,juce::Rectangle<int> r,bool ear) {
        auto name=r.removeFromLeft(83);
        row.name.setBounds(name.removeFromTop(23));
        row.ready.setBounds(name.removeFromTop(16));
        r=r.reduced(0,9);
        row.on.setBounds(r.removeFromLeft(57).reduced(3,0));
        row.mute.setBounds(r.removeFromLeft(57).reduced(3,0));
        auto local=r.removeFromRight(86);
        if(ear) hear_.setBounds(local.reduced(2,0));
        row.gain.setBounds(r.removeFromLeft(r.getWidth()/2).reduced(6,0));
        row.meter.setBounds(r.reduced(5,1));
    }

    TakeOutputPort& port_;
    juce::Label title_,mode_,route_,leaf_,clock_,status_,tapLabel_;
    juce::TextEditor manifest_;
    KeyButton folder_,record_,hear_,checkpoint_;
    std::array<KeyButton,4> tracks_;
    BusRow monitor_,broadcast_;
    int focus_{};
    voxgleam::rack::Id armedCheckpoint_{};
};
} // namespace desktop
