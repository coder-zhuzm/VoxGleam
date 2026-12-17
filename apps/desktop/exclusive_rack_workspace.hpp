#pragma once
#include "apps/desktop/scene_workspace.hpp"
#include <chrono>
#include <functional>
#include <optional>
#include <utility>

namespace desktop {

// Separate opt-in device page inside the existing Rack workspace, preserving
// the classic rack, scenes, takes and their existing transport ownership.
// Production activation must receive a verified Analysis release receipt.
// A read-only host never injects device acquisition permission.
template<class Traits>
class ExclusiveRackWorkspace final : public juce::Component, private juce::Timer {
public:
    using State=voxgleam::rack::PanelState;
    using Completion=std::function<void()>;
    explicit ExclusiveRackWorkspace(std::optional<RackPanel::Readers> classicReaders={})
        :classic_(rackScene::TransportBinding::noInAppTransportsInThisBuild,std::move(classicReaders)) {
        addAndMakeVisible(classic_);
        addChildComponent(device_);
        addAndMakeVisible(classicTab_);
        addAndMakeVisible(deviceTab_);
        addChildComponent(wait_);
        addChildComponent(stay_);
        classicTab_.setComponentID("rack.workspace.classic");
        classicTab_.setButtonText(t("机架工作台"));
        classicTab_.setToggleable(true);
        classicTab_.onClick=[this]{ begin(Departure::classic,{}); };
        deviceTab_.setComponentID("rack.workspace.devices");
        deviceTab_.setButtonText(t(Traits::title));
        if constexpr (requires { Traits::selectionOnly; })
            deviceTab_.setTitle(t("独立选择输入和输出，不启动采集、播放或耳返"));
        deviceTab_.setToggleable(true);
        deviceTab_.onClick=[this] {
            if (pending_!=Departure::none || !analysisReleased_ || nativeFront_) return;
            if constexpr (requires { Traits::offerBacking(device_,classic_); }) {
                if (!Traits::offerBacking(device_,classic_)) return; // accepted import or no import, never partial
            }
            device_.entered(); // reset UI only; never connect or select here
            nativeFront_=true;
            updateFront();
        };
        stay_.setComponentID("rack.workspace.stay");
        stay_.setButtonText(t("留在此页"));
        stay_.setTitle(t("取消离页或退出；不重新启动读盘或音频"));
        wait_.setComponentID("rack.workspace.wait");
        stay_.onClick=[this] {
            if(pending_==Departure::none || pending_==Departure::stay) return;
            pending_=Departure::stay;
            finished_={};
            if(canFinish()) finish();
            else updateFront();
        };
        classic_.onStateChanged=[this](State s){ if (onStateChanged) onStateChanged(s); };
        updateFront();
    }
    ~ExclusiveRackWorkspace() override { stopTimer(); }

    // Call only after Analysis has released its own route. It must not be
    // called by project restoration, startup shortcut or a native callback.
    void enteredRack(bool analysisReleased) {
        if (pending_!=Departure::none) return;
        analysisReleased_=analysisReleased;
        updateFront();
    }
    // Workbench toggles to Analysis only from a positive callback. App uses
    // requestQuit for both titlebar close and system Cmd-Q; no timer timeout
    // ever calls either completion.
    void requestAnalysis(Completion continuation) {
        if (continuation) begin(Departure::analysis,std::move(continuation));
    }
    void requestQuit(Completion continuation) {
        if (continuation) begin(Departure::quit,std::move(continuation));
    }
    void showOccupied() { classic_.showOccupied(); } // legacy simulated preview only
    [[nodiscard]] State state() const { return classic_.state(); }
    [[nodiscard]] bool armEnabled() const { return classic_.armEnabled(); }
    [[nodiscard]] SceneWorkspace& sceneControls() noexcept { return classic_.sceneControls(); }
    void paint(juce::Graphics& g) override { g.fillAll(juce::Colour::fromRGB(15,25,28)); }
    void resized() override {
        auto r=getLocalBounds();
        auto head=r.removeFromTop(36).reduced(9,3);
        classicTab_.setBounds(head.removeFromLeft(112));
        head.removeFromLeft(6);
        deviceTab_.setBounds(head.removeFromLeft(94));
        head.removeFromLeft(8);
        stay_.setBounds(head.removeFromRight(96));
        wait_.setBounds(head.reduced(3,0));
        classic_.setBounds(r);
        // Dedicated page: no overlap with previous rack toolbars/meters.
        device_.setBounds(Traits::bounds(r));
    }
    std::function<void(State)> onStateChanged;
private:
    enum class Departure { none, stay, classic, analysis, quit };
    static juce::String t(const char* s) { return juce::String::fromUTF8(s); }
    static bool exitsWorkspace(Departure d) noexcept {return d==Departure::analysis || d==Departure::quit;}
    [[nodiscard]] bool waitsForReaders() const noexcept {
        return exitsWorkspace(pending_) && (!readerDrain_ || !classic_.readersDrained(*readerDrain_));
    }
    [[nodiscard]] bool canFinish() const noexcept {
        return pending_!=Departure::none && !askingReaderDrain_ && !waitsForReaders() &&
               (!nativeFront_ || device_.mayLeave());
    }
    void begin(Departure why,Completion continuity) {
        // Quit may supersede an already pending Analysis tab change without
        // releasing the drain or retaining that earlier continuation.
        if(pending_!=Departure::none && why<=pending_) return;
        if(!nativeFront_ && why==Departure::classic) return;
        const auto self=juce::Component::SafePointer<ExclusiveRackWorkspace>(this);
        const bool first=pending_==Departure::none;
        pending_=why;
        finished_=std::move(continuity);
        if(first) {
            since_=std::chrono::steady_clock::now();
            if(nativeFront_) Traits::stop(device_);
        }
        if(!self) return;
        if(exitsWorkspace(pending_) && !readerDrain_ && !askingReaderDrain_) {
            askingReaderDrain_=true;
            classic_.setEnabled(false); // no new reads while waiting; contents are unchanged
            const auto observed=classic_.requestReaderDrain();
            if(!self) return;
            readerDrain_=observed;
            askingReaderDrain_=false;
        }
        if(canFinish()) { finish(); return; }
        if(pending_!=Departure::none) startTimerHz(8);
        updateFront();
    }
    void timerCallback() override {
        if(pending_==Departure::none) { stopTimer(); return; }
        if(canFinish()) { finish(); return; }
        updateWaitLabel();
    }
    void finish() {
        // Two independent facts: the classic reader ticket acknowledges no
        // hardware, and the native page proves release for its own lease.
        if(!canFinish()) return;
        if(exitsWorkspace(pending_) && !classic_.finishLeaveAfterReaderDrain(*readerDrain_)) return;
        stopTimer();
        const auto outcome=std::exchange(pending_,Departure::none);
        auto continuation=std::exchange(finished_,{});
        readerDrain_.reset();
        if(outcome==Departure::stay) {
            if(nativeFront_) device_.entered(); // preserve classic's active sub-page/drafts
        } else {
            nativeFront_=false;
            if(exitsWorkspace(outcome)) analysisReleased_=false;
        }
        updateFront();
        // Callback may synchronously hide/destroy the parent. Last action.
        if(continuation) continuation();
    }
    void updateWaitLabel() {
        using namespace std::chrono_literals;
        const bool slow=std::chrono::steady_clock::now()-since_>=3s;
        if(waitsForReaders()) {
            wait_.setText(slow?t("仍在等待机架读线程退出。"):t("正在结束机架读取…"),juce::dontSendNotification);
            return;
        }
        if constexpr (requires { Traits::selectionOnly; }) {
            wait_.setText(slow?t("仍在等待设备列表读取结束，未启动音频。"):
                               t("正在结束设备列表读取…"),juce::dontSendNotification);
        } else {
            wait_.setText(slow?t("未确认声卡释放。可重试停止，不能切页或重开。"):
                               t("等待声卡停止并释放…"),juce::dontSendNotification);
        }
    }
    void updateFront() {
        classic_.setEnabled(!exitsWorkspace(pending_));
        classic_.setVisible(!nativeFront_);
        device_.setVisible(nativeFront_);
        classicTab_.setToggleState(!nativeFront_,juce::dontSendNotification);
        deviceTab_.setToggleState(nativeFront_,juce::dontSendNotification);
        classicTab_.setEnabled(pending_==Departure::none);
        deviceTab_.setEnabled(analysisReleased_ && pending_==Departure::none);
        const bool waiting=pending_!=Departure::none && (nativeFront_ || waitsForReaders());
        wait_.setVisible(waiting);
        stay_.setVisible(waiting && pending_!=Departure::stay);
        if (waiting) updateWaitLabel();
    }
    RackWithScenes classic_;
    typename Traits::Page device_{Traits::access()};
    juce::TextButton classicTab_,deviceTab_,stay_;
    juce::Label wait_;
    Departure pending_{Departure::none};
    Completion finished_;
    std::optional<RackWithScenes::ReaderDrain> readerDrain_;
    std::chrono::steady_clock::time_point since_{};
    bool nativeFront_{},analysisReleased_{},askingReaderDrain_{};
};
}
