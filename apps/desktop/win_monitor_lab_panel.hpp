#pragma once
#ifdef _WIN32
#include "win_monitor_lab_owner.hpp"
#include <juce_gui_basics/juce_gui_basics.h>
#include <array>
#include <limits>

namespace desktop {
class WinMonitorLabPanel final : public juce::Component, private juce::Timer {
    using Owner=win_monitor_lab::Owner;
    using Action=win_monitor_lab::Action;
    using End=win_monitor_lab::End;
    using Selection=win_monitor_lab::Selection;
    using Confirmations=win_monitor_lab::Confirmations;
    using Clock=win_monitor_lab::Clock;
    using Message=win_monitor_lab::Message;
    using Status=voxgleam::rack::wasapi::InspectStatus;
    static juce::String t(const char* text) { return juce::String::fromUTF8(text); }

public:
    using ReadAccess=win_monitor_lab::ReadAccess;
    explicit WinMonitorLabPanel(ReadAccess readAccess=nullptr):owner_(readAccess) {
        for(auto* c:std::array<juce::Component*,21>{
            &title_,&mode_,&refresh_,&input_,&output_,&rate_,&period_,&channel_,&inspect_,
            &inputEvidence_,&outputEvidence_,&clock_,&status_,&headphones_,&mic_,&software_,
            &review_,&start_,&stop_,&footer_,&detail_}) addAndMakeVisible(c);
        title_.setText(t("Windows 耳返 · 实验台"),juce::dontSendNotification);
        title_.setFont(juce::Font(juce::FontOptions(16.f,juce::Font::bold)));
        mode_.setJustificationType(juce::Justification::centredRight);
        mode_.setColour(juce::Label::textColourId,juce::Colour(0xff94ddc3));
        mode_.setText(owner_.nativeAvailable()?t("实验构建"):t("只读 · 试听关闭"),juce::dontSendNotification);
        mode_.setTooltip(owner_.nativeAvailable()?t("检测到实验入口，开始仍须确认 Windows 麦克风权限"):
            t("未启用原生试听，或没有可信的 Windows 麦克风权限读取器"));
        buttons(refresh_, "刷新设备", "只列出当前端点，不会接通麦克风");
        buttons(inspect_, "查格式", "只检查这对输入和输出的格式与周期");
        buttons(review_, "审阅试听", "核对设备、格式、耳机和麦克风同意");
        buttons(start_, "开始 6 秒试听", "最终确认本次使用所选耳机和麦克风");
        buttons(stop_, "取消 / 停止", "撤销本次试听并等待驱动关闭回执");
        start_.setColour(juce::TextButton::buttonColourId,juce::Colour(0xff17634c));
        stop_.setColour(juce::TextButton::buttonColourId,juce::Colour(0xff5f353c));
        initBox(input_,"选择麦克风输入"); initBox(output_,"选择耳机输出");
        initBox(rate_,"采样率"); initBox(period_,"周期"); initBox(channel_,"物理输入");
        rate_.addItem("44.1 kHz",44100); rate_.addItem("48 kHz",48000);
        period_.addItem(t("128 帧"),128); period_.addItem(t("256 帧"),256);
        for(int i=1;i<=32;++i) channel_.addItem(t("输入 ")+juce::String(i),i);
        headlines(headphones_,"已戴耳机，音量已调低");
        headlines(mic_,"允许本次采集所选麦克风");
        headlines(software_,"只用软件耳返，已关闭声卡直通");
        for(auto* c:{&inputEvidence_,&outputEvidence_,&clock_,&detail_,&footer_}) {
            c->setFont(juce::Font(juce::FontOptions(12.5f)));
            c->setColour(juce::Label::textColourId,juce::Colour(0xffa9b7be));
            c->setMinimumHorizontalScale(.82f);
        }
        status_.setFont(juce::Font(juce::FontOptions(13.f,juce::Font::bold)));
        footer_.setText(t("不录音、不推流，不会替换成系统默认设备。"),juce::dontSendNotification);
        for(auto* c:{&input_,&output_,&rate_,&period_,&channel_}) c->onChange=[this]{selectionChanged();};
        for(auto* c:{&headphones_,&mic_,&software_}) c->onClick=[this]{
            reviewExpires_={};
            if(!busy_ && reviewed_) setStatus(t("确认选项已变更。请重新审阅。"));
            reviewed_=false; updateControls();
        };
        refresh_.onClick=[this]{refresh();};
        inspect_.onClick=[this]{inspect();};
        review_.onClick=[this]{review();};
        start_.onClick=[this]{startAudition();};
        stop_.onClick=[this]{cancelCurrent();};
        blankEvidence();
        setStatus(t("先刷新，再分别选择输入和耳机输出。"));
        updateControls();
        startTimerHz(20);
    }
    ~WinMonitorLabPanel() override {
        stopTimer();
        // Host must wait for mayLeave(). Owner destructor is a defensive
        // join, not permission to destroy while the driver is draining.
        owner_.cancel();
    }

    void requestLeave() {
        if(leaving_) return;
        leaving_=true;
        resetReview();
        owner_.requestClear();
        if(busy_) setStatus(t("正在取消并确认设备关闭…"));
        updateControls();
    }
    [[nodiscard]] bool mayLeave() const noexcept {
        return leaving_ && !busy_ && !quarantined_ && owner_.mayLeave();
    }
    void entered() {
        if(!leaving_ || !mayLeave()) return;
        leaving_=false;
        newRevision(); resetEvidence();
        clearSelections();
        setStatus(t("先刷新，再分别选择输入和耳机输出。"));
        updateControls(); // never reads, opens or selects a device automatically
    }

    void paint(juce::Graphics& g) override {
        g.fillAll(juce::Colour(0xff11181b));
        const auto section=[&](juce::Rectangle<int> r) {
            g.setColour(juce::Colour(0xff192226));
            g.fillRoundedRectangle(r.toFloat(),8.f);
            g.setColour(juce::Colour(0xff2a393e));
            g.drawRoundedRectangle(r.toFloat().reduced(.5f),8.f,1.f);
        };
        section(selectionCard_); section(evidenceCard_); section(actionCard_);
    }
    void resized() override {
        auto r=getLocalBounds().reduced(14,10);
        auto bar=r.removeFromTop(29);
        refresh_.setBounds(bar.removeFromRight(96));
        mode_.setBounds(bar.removeFromRight(137).reduced(4,0));
        title_.setBounds(bar);
        r.removeFromTop(8);
        selectionCard_=r.removeFromTop(78);
        auto selection=selectionCard_.reduced(10,7);
        auto devices=selection.removeFromTop(29);
        input_.setBounds(devices.removeFromLeft((devices.getWidth()-8)/2));
        devices.removeFromLeft(8); output_.setBounds(devices);
        selection.removeFromTop(5);
        inspect_.setBounds(selection.removeFromRight(96));
        selection.removeFromRight(8);
        rate_.setBounds(selection.removeFromLeft((selection.getWidth()-14)/3));
        selection.removeFromLeft(7);
        period_.setBounds(selection.removeFromLeft((selection.getWidth()-7)/2));
        selection.removeFromLeft(7); channel_.setBounds(selection);
        r.removeFromTop(8);
        evidenceCard_=r.removeFromTop(106);
        auto ev=evidenceCard_.reduced(10,6);
        inputEvidence_.setBounds(ev.removeFromTop(21));
        outputEvidence_.setBounds(ev.removeFromTop(21));
        clock_.setBounds(ev.removeFromTop(23));
        detail_.setBounds(ev);
        r.removeFromTop(8);
        actionCard_=r.removeFromTop(133);
        auto actions=actionCard_.reduced(10,6);
        headphones_.setBounds(actions.removeFromTop(24));
        mic_.setBounds(actions.removeFromTop(24));
        software_.setBounds(actions.removeFromTop(24));
        actions.removeFromTop(5);
        stop_.setBounds(actions.removeFromRight(104));
        actions.removeFromRight(6);
        start_.setBounds(actions.removeFromRight(138));
        actions.removeFromRight(6);
        review_.setBounds(actions.removeFromRight(105));
        r.removeFromTop(4);
        status_.setBounds(r.removeFromTop(25));
        footer_.setBounds(r.removeFromTop(20));
    }

private:
    static void buttons(juce::TextButton& b,const char* label,const char* description) {
        b.setButtonText(t(label)); b.setTitle(t(description));
    }
    static void headlines(juce::ToggleButton& b,const char* label) {
        b.setButtonText(t(label)); b.setTitle(t(label));
    }
    static void initBox(juce::ComboBox& b,const char* label) {
        b.setTextWhenNothingSelected(t(label)); b.setTitle(t(label)); b.setEditableText(false);
    }
    [[nodiscard]] Selection selection() const noexcept {
        return {input_.getSelectedId(),output_.getSelectedId(),static_cast<unsigned>(rate_.getSelectedId()),
                static_cast<unsigned>(period_.getSelectedId()),static_cast<unsigned>(channel_.getSelectedId())};
    }
    [[nodiscard]] Confirmations confirmations() const noexcept {
        return {headphones_.getToggleState(),mic_.getToggleState(),software_.getToggleState()};
    }
    [[nodiscard]] bool completeSelection() const noexcept {
        const auto s=selection();
        return s.capture>0 && s.playback>0 && s.rate && s.period && s.channel>=1 && s.channel<=32;
    }
    void setStatus(const juce::String& s,bool alert=false) {
        status_.setColour(juce::Label::textColourId,alert?juce::Colour(0xfff9a8a0):juce::Colour(0xffedf2f1));
        status_.setText(s,juce::dontSendNotification);
        // Tooltip conveys the complete reason even in a constrained host.
        status_.setTooltip(s);
    }
    void resetReview() {
        reviewed_=false; reviewExpires_={};
        for(auto* c:{&headphones_,&mic_,&software_}) c->setToggleState(false,juce::dontSendNotification);
    }
    void blankEvidence() {
        inputEvidence_.setText(t("输入  ·  未核对"),juce::dontSendNotification);
        outputEvidence_.setText(t("输出  ·  未核对"),juce::dontSendNotification);
        clock_.setText(t("时钟  ·  未知"),juce::dontSendNotification);
        detail_.setText({},juce::dontSendNotification);
    }
    void resetEvidence() { verified_=false; resetReview(); blankEvidence(); }
    void newRevision() noexcept {
        if(revision_!=std::numeric_limits<std::uint64_t>::max()) ++revision_;
        else exhausted_=true;
    }
    void clearSelections() {
        input_.clear(juce::dontSendNotification); output_.clear(juce::dontSendNotification);
        rate_.setSelectedId(0,juce::dontSendNotification); period_.setSelectedId(0,juce::dontSendNotification);
        channel_.setSelectedId(0,juce::dontSendNotification);
    }
    void selectionChanged() {
        newRevision(); resetEvidence();
        setStatus(completeSelection()?t("已选定。下一步：查格式。"):t("选好输入、输出、采样率、周期和物理输入。"));
        updateControls();
    }
    [[nodiscard]] bool canAct() const noexcept { return !busy_ && !leaving_ && !quarantined_ && !exhausted_; }
    void updateControls() {
        const bool idle=canAct();
        const bool native=owner_.nativeAvailable();
        const bool proof=idle && verified_ && native;
        refresh_.setEnabled(idle);
        for(auto* b:{&input_,&output_,&rate_,&period_,&channel_}) b->setEnabled(idle);
        inspect_.setEnabled(idle && completeSelection());
        for(auto* b:{&headphones_,&mic_,&software_}) b->setEnabled(proof);
        review_.setEnabled(proof && confirmations().all());
        start_.setEnabled(proof && confirmations().all() && reviewed_ && Clock::now()<reviewExpires_);
        stop_.setEnabled(!quarantined_ && (busy_.has_value() || reviewed_));
    }
    void submit(Action action) {
        if(!canAct()) return;
        if(owner_.post({action,selection(),confirmations(),revision_,reviewExpires_,std::stop_source{}}))
            busy_=action;
        updateControls();
    }
    void refresh() {
        if(!canAct()) return;
        newRevision(); resetEvidence(); clearSelections();
        submit(Action::refresh);
        if(busy_) setStatus(t("正在列出端点，不会打开设备…"));
    }
    void inspect() {
        if(!canAct() || !completeSelection()) return;
        newRevision(); resetEvidence();
        submit(Action::inspect);
        if(busy_) setStatus(t("正在读取所选两端的共享格式…"));
    }
    void review() {
        if(!canAct() || !verified_ || !owner_.nativeAvailable() || !confirmations().all()) return;
        reviewed_=true;
        reviewExpires_=Clock::now()+std::chrono::seconds(30);
        setStatus(t("确认仅用当前耳机和麦克风。请在 30 秒内开始，试听最长 6 秒。"));
        updateControls();
    }
    void startAudition() {
        if(!canAct() || !reviewed_ || Clock::now()>=reviewExpires_ ||
           !verified_ || !owner_.nativeAvailable() || !confirmations().all()) return;
        submit(Action::audition);
        if(busy_) {
            resetReview(); verified_=false;
            setStatus(t("正在核对权限和端点。时钟稳定前保持静音…"));
        }
        updateControls();
    }
    void cancelCurrent() {
        resetReview(); verified_=false;
        if(busy_) {
            setStatus(t("正在停止并等待驱动回执…"));
            owner_.cancel(); // never waits for WASAPI on the message thread
        } else setStatus(t("已取消本次确认。再次试听前请重新查格式。"));
        updateControls();
    }

    static juce::String snapshot(const char* label,const voxgleam::rack::wasapi::EngineSnapshot& e) {
        return t(label)+"  ·  "+juce::String(e.rate)+" Hz / "+juce::String(e.channels)+t(" 声道 / FP32 · 当前 ")+
            juce::String(e.frames)+t(" 帧，默认 ")+juce::String(e.defaultFrames)+t(" 帧");
    }
    static juce::String diagnosis(Status s) {
        switch(s) {
        case Status::clockUnverified: return t("精确格式匹配；仅凭相同周期和采样率不能确认共钟。");
        case Status::staleSelection: return t("端点已变化。请刷新，重新选择。");
        case Status::invalidRequest: return t("请求的采样率、周期或物理输入不支持。");
        case Status::client3Unavailable: return t("此系统或驱动缺少 IAudioClient3。");
        case Status::denied: return t("Windows 拒绝设备访问。");
        case Status::busy: return t("设备占用。不会切换到其它设备。");
        case Status::disconnected: return t("设备已断开。");
        case Status::unsupportedFormat: return t("不支持精确的 FP32 共享格式。");
        case Status::unsupportedChannel: return t("所选物理输入或耳机输出声道不匹配。");
        case Status::rateMismatch: return t("设备的实际采样率与选择不符。");
        case Status::periodMismatch: return t("设备的实际共享周期与选择不符。");
        case Status::invalidPeriod: return t("驱动报告的周期参数不一致。");
        case Status::observationChanged: return t("两次读数不同。请重新查格式。");
        case Status::cancelled: return t("已取消格式检查。");
        default: return t("未能核对这对端点的格式。");
        }
    }
#ifdef VOXGLEAM_WINDOWS_LAB_PAGE_HAS_NATIVE
    static juce::String finishReason(const Message& m) {
        using Probe=voxgleam::rack::wasapi::ProbeEnd;
        switch(m.probeEnd) {
        case Probe::elapsed: return m.submitted?t("已到试听时限"):t("无非静音帧");
        case Probe::cancelled: return t("你已停止试听");
        case Probe::invalidClock: return t("设备时钟证据无效");
        case Probe::invalidPacket: return t("驱动缓冲数据异常");
        case Probe::fifoFault: return t("异钟缓冲或稳定证据不足");
        case Probe::noBridgedBlocks: return t("没有通过稳定窗");
        case Probe::staleSelection: return t("端点或会话租约已变化");
        case Probe::inspectionRejected: return t("端点复核未通过");
        case Probe::nativeFault: return t("WASAPI 错误 0x")+juce::String::toHexString(m.nativeCode);
        default: return {};
        }
    }
#endif
    void apply(Message m) {
        busy_.reset();
        if(m.end==End::closeUnknown) { // never suppress critical receipt on stale UI revision
            quarantined_=true; resetEvidence();
            setStatus(t("关闭未确认。保持当前页，禁止重新连接。"),true);
            detail_.setText(t("关闭回执 0x")+juce::String::toHexString(static_cast<int>(m.closeCode)),
                            juce::dontSendNotification);
            return;
        }
        if(m.revision!=revision_) return;
        if(leaving_ && m.action!=Action::audition) {setStatus(t("已停止设备读取。")); return;}
        if(m.action==Action::refresh) {
            for(const auto& row:m.rows) {
                auto& list=row.flow==voxgleam::rack::wasapi::Flow::capture?input_:output_;
                auto name=juce::String(row.label.c_str());
                if(row.sessionOnly) name+=t(" · 仅本次");
                list.addItem(name,row.index);
            }
            if(m.end==End::refreshed) setStatus(t("已刷新。请分别选择输入与耳机输出。"));
            else if(m.end==End::noPair) setStatus(t("没找到可精确绑定的双端点。"));
            else if(m.end==End::cancelled) setStatus(t("已取消刷新。"));
            else setStatus(t("读取端点失败。"),true);
            return;
        }
        if(m.action==Action::inspect) {
            if(m.inspection.pair) {
                inputEvidence_.setText(snapshot("输入",m.inspection.pair->capture),juce::dontSendNotification);
                outputEvidence_.setText(snapshot("输出",m.inspection.pair->playback),juce::dontSendNotification);
            }
            clock_.setText(t("时钟  ·  共钟未证实；实际试听先测异钟。"),juce::dontSendNotification);
            verified_=m.end==End::inspected && m.inspection.status==Status::clockUnverified &&
                m.inspection.pair.has_value();
            if(m.end==End::noPair) setStatus(t("这对端点无法精确绑定。请核对两端选择。"),true);
            else if(m.end==End::cancelled) setStatus(t("已取消格式检查。"));
            else setStatus(diagnosis(m.inspection.status),!verified_);
            return;
        }

        if(m.qualifying) {
            clock_.setText(t("异钟候选  ·  相对漂移 ")+juce::String(m.relativePpm,1)+t(" ppm；未认定共钟"),
                           juce::dontSendNotification);
        } else clock_.setText(t("时钟  ·  没有可确认的稳定窗口"),juce::dontSendNotification);
        detail_.setText(t("非静音提交 ")+juce::String(static_cast<juce::int64>(m.submitted))+
            t(" 帧 · 缓冲峰值 ")+juce::String(m.peakBuffered)+t(" 帧 · 欠载 / 溢出 ")+
            juce::String(m.underruns)+" / "+juce::String(m.overruns),juce::dontSendNotification);
        if(m.end==End::closedAndDrained) {
            auto label=m.submitted?t("已确认停止并清空设备缓冲"):
                                   t("已确认停止，未提交非静音帧");
#ifdef VOXGLEAM_WINDOWS_LAB_PAGE_HAS_NATIVE
            const auto reason=finishReason(m);
            if(reason.isNotEmpty()) label+=t(" · ")+reason;
#endif
            setStatus(label);
        }
        else if(m.end==End::denied) setStatus(t("Windows 麦克风权限未确认或已拒绝。没有启动试听。"),true);
        else if(m.end==End::needsRefresh) setStatus(t("设备、格式或确认已变化。请刷新后重试。"),true);
        else if(m.end==End::cancelled) setStatus(t("已取消；未开启音频流。"));
        else if(m.end==End::noStreamAcquired) {
#ifdef VOXGLEAM_WINDOWS_LAB_PAGE_HAS_NATIVE
            using Probe=voxgleam::rack::wasapi::ProbeEnd;
            if(m.probeEnd==Probe::staleSelection) setStatus(t("精确端点已变化。未开启音频流。"),true);
            else if(m.probeEnd==Probe::cancelled) setStatus(t("已取消；未开启音频流。"));
            else if(m.probeEnd==Probe::inspectionRejected && m.inspection.status!=Status::clockUnverified)
                setStatus(diagnosis(m.inspection.status),true);
            else if(m.probeEnd==Probe::nativeFault && m.nativeCode)
                setStatus(t("未取得音频流 · ")+finishReason(m),true);
            else setStatus(t("未取得音频流。请核对设备、占用和系统权限。"),true);
#else
            setStatus(t("未开启音频流。"));
#endif
        } else setStatus(t("试听未能启动。请重新查格式。"),true);
    }
    void timerCallback() override {
        if(auto m=owner_.take()) {apply(std::move(*m));updateControls();}
        if(reviewed_ && Clock::now()>=reviewExpires_) {
            reviewed_=false;
            setStatus(t("本次确认已过期。请重新审阅。"));
            updateControls();
        }
    }

    Owner owner_;
    juce::Label title_,mode_,inputEvidence_,outputEvidence_,clock_,status_,footer_,detail_;
    juce::TextButton refresh_,inspect_,review_,start_,stop_;
    juce::ToggleButton headphones_,mic_,software_;
    juce::ComboBox input_,output_,rate_,period_,channel_;
    juce::Rectangle<int> selectionCard_,evidenceCard_,actionCard_;
    std::optional<Action> busy_;
    Clock::time_point reviewExpires_{};
    std::uint64_t revision_{1};
    bool verified_{},reviewed_{},leaving_{},quarantined_{},exhausted_{};
};
} // namespace desktop
#endif
