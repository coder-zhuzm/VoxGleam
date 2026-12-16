#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "core/use_case/trial_features.hpp"
#include <functional>
#include <thread>

namespace desktop {
namespace trial = voxgleam::app::trial;

// Hooks run only on the message thread. Workbench must return a fresh trusted
// selection (including epoch) or nullopt when its context is not permitted.
// Call invalidateSelection() on source, range, project, or mode changes and
// recreate the panel for a new owner.
class TrialFeaturePanel final : public juce::Component, private juce::Timer {
public:
    using Current = std::function<std::optional<trial::Selection>()>;
    using Aim = std::function<trial::Aim()>;
    // This reports only an explicit local copy event. It never receives the
    // copied text, introduces response trust, or tells a host to send it.
    using CopyObserved = std::function<void(std::uint64_t ownerEpoch)>;

    TrialFeaturePanel(Current current,Aim aim,CopyObserved copied={})
        : current_(std::move(current)), aim_(std::move(aim)), copyObserved_(std::move(copied)) {
        setTitle(tx("本地试音特征"));
        setFocusContainerType(FocusContainerType::focusContainer);
        label(head_,tx("前 5 秒 · 本地特征"),paper);
        label(level_,{},paper);
        label(peak_,{},quiet);
        label(note_,tx("从所选片段的开头量测"),quiet);
        label(pct_,{},quiet);
        note_.setComponentID("trial.note");
        label(caption_,tx("频带 · 相对能量"),quiet);
        for (std::size_t i=0;i<bandNames_.size();++i) {
            const auto freq=[](unsigned hz) {
                return hz<1000 ? juce::String(hz) : juce::String(hz/1000)+"k";
            };
            label(bandNames_[i],freq(trial::edges[i])+tx("–")+freq(trial::edges[i+1])+" Hz",paper);
            label(bandValues_[i],juce::String{},quiet);
            bandValues_[i].setJustificationType(juce::Justification::centredRight);
        }
        button(measure_,"trial.measure",1);
        button(copy_,"trial.copy",2);
        copy_.setEnabled(false);
        measure_.onClick=[this]{ measure(); };
        copy_.onClick=[this]{ copy(); };
        showMetrics();
        updateButtons();
        startTimerHz(8);
    }
    ~TrialFeaturePanel() override {
        stopTimer();
        worker_.request_stop();
        if (worker_.joinable()) worker_.join();
    }
    [[nodiscard]] bool focusMeasure() {
        if (!measure_.isEnabled()) return false;
        measure_.grabKeyboardFocus();
        return true;
    }
    void invalidateSelection(bool silent=false) {
        worker_.request_stop();
        bound_.reset();
        displayed_.reset();
        activeRequest_.reset();
        note_.setText(silent ? tx("从所选片段的开头量测") : tx("选区已变化，请重新量测"),
                      juce::dontSendNotification);
        showMetrics();
        updateButtons();
    }
    void paint(juce::Graphics& g) override {
        g.fillAll(bg);
        g.setColour(face);
        g.fillRect(getLocalBounds().removeFromTop(40));
        g.setColour(line);
        g.drawHorizontalLine(39,0.f,static_cast<float>(getWidth()));
        const auto y0=123;
        const auto available=(std::max)(0,getWidth()-170);
        for (std::size_t i=0;i<bandNames_.size();++i) {
            const int y=y0+23*static_cast<int>(i)+10;
            g.setColour(line);
            g.fillRect(104,y,available,4);
            if (displayed_) {
                const auto v=juce::jlimit(-60,0,displayed_->numbers().relativeBandDb[i]);
                g.setColour(mint);
                g.fillRect(104,y,available*(v+60)/60,4);
            }
        }
    }
    void resized() override {
        auto r=getLocalBounds();
        auto bar=r.removeFromTop(40).reduced(10,5);
        copy_.setBounds(bar.removeFromRight(100));
        bar.removeFromRight(5);
        measure_.setBounds(bar.removeFromRight(92));
        head_.setBounds(bar);
        r.reduce(10,0);
        level_.setBounds(r.withY(47).withHeight(22));
        peak_.setBounds(r.withY(69).withHeight(21));
        pct_.setBounds(r.withY(90).withHeight(18));
        caption_.setBounds(r.withY(107).withHeight(16));
        for (std::size_t i=0;i<bandNames_.size();++i) {
            const int y=123+23*static_cast<int>(i);
            bandNames_[i].setBounds(r.withY(y).withHeight(22).withWidth(90));
            bandValues_[i].setBounds(r.withY(y).withHeight(22).withX(getWidth()-61).withWidth(51));
        }
        note_.setBounds(r.withY(287).withHeight(24));
    }
private:
    using String=juce::String;
    static String tx(const char* utf8) { return String::fromUTF8(utf8); }
    static inline const auto bg=juce::Colour::fromRGB(15,25,28);
    static inline const auto face=juce::Colour::fromRGB(23,36,40);
    static inline const auto line=juce::Colour::fromRGB(53,72,75);
    static inline const auto paper=juce::Colour::fromRGB(225,236,231);
    static inline const auto quiet=juce::Colour::fromRGB(155,176,174);
    static inline const auto mint=juce::Colour::fromRGB(177,246,161);
    void label(juce::Label& l,const String& text,juce::Colour colour) {
        l.setColour(juce::Label::textColourId,colour);
        l.setFont(juce::Font(juce::FontOptions(13.f)));
        l.setBorderSize(juce::BorderSize<int>(0));
        l.setMinimumHorizontalScale(.75f);
        l.setText(text,juce::dontSendNotification);
        addAndMakeVisible(l);
    }
    void button(juce::TextButton& b,const char* id,int order) {
        b.setComponentID(id);
        b.setExplicitFocusOrder(order);
        b.setColour(juce::TextButton::buttonColourId,face);
        b.setColour(juce::TextButton::textColourOffId,paper);
        addAndMakeVisible(b);
    }
    void showMetrics() {
        if (!displayed_) {
            level_.setText(tx("暂无量测"),juce::dontSendNotification);
            peak_.setText({},juce::dontSendNotification);
            pct_.setText({},juce::dontSendNotification);
            for(auto& v:bandValues_) v.setText("—",juce::dontSendNotification);
        } else {
            const auto& n=displayed_->numbers();
            level_.setText("RMS "+String(n.rmsDbfs)+tx(" dBFS  ·  样本峰 ")+String(n.samplePeakDbfs)+" dBFS",
                           juce::dontSendNotification);
            const auto lufs=n.integratedLufs ? String(*n.integratedLufs)+" LUFS" : tx("响度未测");
            const auto tp=n.truePeakDbtp ? tx("真峰 ")+String(*n.truePeakDbtp)+" dBTP" : tx("真峰未测");
            peak_.setText(lufs+tx("  ·  ")+tp,juce::dontSendNotification);
            pct_.setText(tx("活动窗 ")+String(n.activePct)+tx("%  ·  10 ms RMS / −58 dBFS"),
                         juce::dontSendNotification);
            for(std::size_t i=0;i<bandValues_.size();++i)
                bandValues_[i].setText(String(n.relativeBandDb[i])+" dB",juce::dontSendNotification);
        }
        repaint();
    }
    [[nodiscard]] std::optional<trial::Selection> selection() const {
        return current_ ? current_() : std::nullopt;
    }
    void updateButtons() {
        const auto current=selection();
        measure_.setEnabled(bool(current) && !busy_);
        copy_.setEnabled(!busy_ && displayed_ && bound_ && current==bound_);
    }
    void timerCallback() override {
        const auto current=selection();
        if ((bound_ && current!=bound_) || (activeRequest_ && current!=*activeRequest_))
            invalidateSelection();
        updateButtons();
    }
    static String reason(trial::Reason e) {
        switch (e) {
            case trial::Reason::shortSelection: return tx("选区不足 5 秒");
            case trial::Reason::silence: return tx("片段太安静或有效信号不足");
            case trial::Reason::clipping: return tx("输入削波，建议换段");
            case trial::Reason::unusableSpectrum: return tx("这段没有足够的频带能量");
            case trial::Reason::cancelled: return tx("已取消");
            case trial::Reason::binding: return tx("选区或 WAV 已变化");
            case trial::Reason::meter: return tx("可靠计量失败");
            default: return tx("未能量测");
        }
    }
    void measure() {
        if (busy_) return;
        auto current=selection();
        if (!current) { updateButtons(); return; }
        if (worker_.joinable()) worker_.join();
        bound_.reset();
        displayed_.reset();
        activeRequest_=std::make_shared<const trial::Selection>(std::move(*current));
        busy_=true;
        note_.setText(tx("正在量测…"),juce::dontSendNotification);
        showMetrics();
        updateButtons();
        worker_=std::jthread([safe=SafePointer<TrialFeaturePanel>(this),key=activeRequest_](std::stop_token stop) {
            const auto result=trial::Trial::extract(*key,stop);
            juce::MessageManager::callAsync([safe,result,key] {
                if (safe) safe->complete(key,result);
            });
        });
    }
    void complete(const std::shared_ptr<const trial::Selection>& key,const trial::Trial::Extraction& result) {
        busy_=false;
        // The owner already cleared this ticket. A canceled/stale worker
        // must not replace a silent dismissal with a new notification.
        if (activeRequest_!=key) { updateButtons(); return; }
        const auto current=selection();
        if (current!=*key) { invalidateSelection(); return; }
        activeRequest_.reset();
        if (result.preview) {
            bound_=*key;
            displayed_=result.preview;
        }
        note_.setText(displayed_ ? tx("仅复制数值与建议格式 · 不发送") : reason(result.error),
                      juce::dontSendNotification);
        showMetrics();
        updateButtons();
    }
    void copy() {
        const auto current=selection();
        if (!copy_.isEnabled() || busy_ || !current || !aim_) return;
        const auto approved=trial::Trial::forCopy(displayed_,*current,aim_(),trial::Consent::confirmedLocally);
        if (!approved) {
            invalidateSelection();
            return;
        }
        // Only this deliberate control event can modify the clipboard.
        juce::SystemClipboard::copyTextToClipboard(String::fromUTF8(approved->c_str()));
        note_.setText(tx("已复制特征 JSON · 未发送"),juce::dontSendNotification);
        if (copyObserved_) copyObserved_(current->ownerEpoch);
    }
    Current current_;
    Aim aim_;
    CopyObserved copyObserved_;
    bool busy_{};
    std::optional<trial::Selection> bound_;
    std::shared_ptr<const trial::Selection> activeRequest_;
    trial::Trial::Ticket displayed_;
    std::jthread worker_;
    juce::Label head_,level_,peak_,pct_,caption_,note_;
    std::array<juce::Label,7> bandNames_,bandValues_;
    juce::TextButton measure_{tx("量测")},copy_{tx("复制特征")};
};
} // namespace desktop
