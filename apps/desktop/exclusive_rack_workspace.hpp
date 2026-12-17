#pragma once
#include "apps/desktop/scene_workspace.hpp"
#include <chrono>
#include <functional>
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
    ExclusiveRackWorkspace() {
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
        stay_.setButtonText(t("留在此页"));
        if constexpr (requires { Traits::selectionOnly; })
            stay_.setTitle(t("取消离页或退出，但不恢复已经结束的设备读取"));
        else
            stay_.setTitle(t("取消离页或退出，但保留停流请求"));
        wait_.setComponentID("rack.workspace.wait");
        stay_.onClick=[this] {
            if (pending_==Departure::none || !nativeFront_) return;
            pending_=Departure::stay;
            finished_={};
            updateFront();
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
    void begin(Departure why,Completion continuity) {
        // A quit can supersede a pending tab change. A duplicate/lower
        // priority request cannot enqueue another completion or activate.
        if (pending_!=Departure::none && why<=pending_) return;
        if (!nativeFront_ && why==Departure::classic) return;
        const bool first=pending_==Departure::none;
        pending_=why;
        finished_=std::move(continuity);
        if (!nativeFront_) { finish(); return; }
        if (first) {
            since_=std::chrono::steady_clock::now();
            Traits::stop(device_);
            startTimerHz(8);
        }
        updateFront();
    }
    void timerCallback() override {
        if (pending_==Departure::none) { stopTimer(); return; }
        if (device_.mayLeave()) { finish(); return; }
        updateWaitLabel();
    }
    void finish() {
        // A stop acknowledgement is the only authority for leaving a native
        // page. Keep it mounted through failure/timeout with Stop accessible.
        if (nativeFront_ && !device_.mayLeave()) return;
        stopTimer();
        const auto outcome=std::exchange(pending_,Departure::none);
        auto continuation=std::exchange(finished_,{});
        if (outcome==Departure::stay) {
            device_.entered(); // can only run after positive stop receipt
        } else {
            nativeFront_=false;
            if (outcome==Departure::analysis || outcome==Departure::quit) {
                analysisReleased_=false;
                classic_.leave();
            }
        }
        updateFront();
        // Callback may synchronously hide/destroy the parent. Last action.
        if (continuation) continuation();
    }
    void updateWaitLabel() {
        using namespace std::chrono_literals;
        const bool slow=std::chrono::steady_clock::now()-since_>=3s;
        if constexpr (requires { Traits::selectionOnly; }) {
            wait_.setText(slow?t("仍在等待设备列表读取结束，未启动音频。"):
                               t("正在结束设备列表读取…"),juce::dontSendNotification);
        } else {
            wait_.setText(slow?t("未确认声卡释放。可重试停止，不能切页或重开。"):
                               t("等待声卡停止并释放…"),juce::dontSendNotification);
        }
    }
    void updateFront() {
        classic_.setVisible(!nativeFront_);
        device_.setVisible(nativeFront_);
        classicTab_.setToggleState(!nativeFront_,juce::dontSendNotification);
        deviceTab_.setToggleState(nativeFront_,juce::dontSendNotification);
        classicTab_.setEnabled(pending_==Departure::none);
        deviceTab_.setEnabled(analysisReleased_ && pending_==Departure::none);
        const bool waiting=nativeFront_ && pending_!=Departure::none;
        wait_.setVisible(waiting);
        stay_.setVisible(waiting && pending_!=Departure::stay);
        if (waiting) updateWaitLabel();
    }
    RackWithScenes classic_{rackScene::TransportBinding::noInAppTransportsInThisBuild};
    typename Traits::Page device_{Traits::access()};
    juce::TextButton classicTab_,deviceTab_,stay_;
    juce::Label wait_;
    Departure pending_{Departure::none};
    Completion finished_;
    std::chrono::steady_clock::time_point since_{};
    bool nativeFront_{},analysisReleased_{};
};
}
