#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "core/recording/windows_mic_privacy_diagnostic.hpp"
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stop_token>
#include <thread>
#include <utility>

namespace desktop {
namespace winMicPrivacy=voxgleam::recording::windows_mic_privacy_diagnostic;

// Presentation only. The host supplies local picker revision/row and an
// already-safe friendly label. No route, endpoint handle/ID, audio controls
// or wire into a permission provider exists here.
class WinMicPrivacyPanel final : public juce::Component, private juce::Timer {
public:
    struct Selection {
        std::uint64_t catalog{};
        std::size_t inputRow{};
        juce::String label;
        bool operator==(const Selection&) const=default;
    };
    using Reader=std::function<winMicPrivacy::Status(winMicPrivacy::ExplicitCheck&,std::stop_token)>;

    // Future in-process mount only; both build flags must be enabled on
    // the exact Windows workbench executable. No helper or relaunch.
    [[nodiscard]] static Reader sameExecutableReader() {
#if defined(_WIN32) && defined(VOXGLEAM_ENABLE_WINDOWS_MIC_PRIVACY_PRESENTER) && VOXGLEAM_ENABLE_WINDOWS_MIC_PRIVACY_PRESENTER && \
    defined(VOXGLEAM_ENABLE_WINDOWS_MIC_PRIVACY_DIAGNOSTIC) && VOXGLEAM_ENABLE_WINDOWS_MIC_PRIVACY_DIAGNOSTIC
        return [](winMicPrivacy::ExplicitCheck& action,std::stop_token stop) {
            // A synchronous WinRT check isn't cancellable; prevent overlapping
            // native checks even if an old layout is destroyed then rebuilt.
            static std::atomic_bool occupied{};
            if (stop.stop_requested() || occupied.exchange(true)) return winMicPrivacy::Status::unknown;
            struct Clear {std::atomic_bool& flag; ~Clear(){flag.store(false);}} clear{occupied};
            if (stop.stop_requested()) return winMicPrivacy::Status::unknown;
            return winMicPrivacy::checkNative(action);
        };
#else
        return {};
#endif
    }

    // Injected readers are UI-independent and must own captured inputs.
    // Construction, selection events and showing this component never read.
    explicit WinMicPrivacyPanel(Reader reader) : reader_(std::move(reader)) {
        setTitle(t("Windows 系统麦克风权限，只读检查"));
        for (auto* c:std::array<juce::Component*,5>{&title_,&currentInput_,&state_,&scope_,&check_})
            addAndMakeVisible(c);
        title_.setText(t("系统麦克风权限"),juce::dontSendNotification);
        title_.setFont(juce::Font(juce::FontOptions(14.f,juce::Font::bold)));
        currentInput_.setComponentID("winglobalmic.selection");
        state_.setComponentID("winglobalmic.status");
        scope_.setComponentID("winglobalmic.scope");
        scope_.setText(t("仅查看本应用的系统状态，不是单个麦克风的授权，不会开始录音。"),juce::dontSendNotification);
        scope_.setTooltip(scope_.getText());
        for (auto* label:{&title_,&currentInput_,&state_,&scope_}) label->setMinimumHorizontalScale(.82f);
        check_.setComponentID("winglobalmic.check");
        check_.setButtonText(t("检查系统权限"));
        check_.setTitle(t("只读取 Windows 系统麦克风状态，不请求授权"));
        check_.setWantsKeyboardFocus(true);
        check_.onClick=[this]{ check(); };
        present();
    }
    ~WinMicPrivacyPanel() override {
        stopTimer();
        if (job_) job_->stop.request_stop(); // WinRT may finish later; never waits on the UI thread
    }

    // Owner-thread only. Choose remains the picker's operation; the
    // diagnostic simply follows its slot/revision for display/freshness.
    void followSelection(Selection latest) {
        if (!latest.inputRow) latest.label.clear();
        else latest.label=latest.label.replaceCharacters("\n\r\t","   ").substring(0,96).trim();
        if (selected_==latest) return;
        selected_=std::move(latest);
        invalidate();
    }
    // Call on refresh *begin* (not only when results land), topology change
    // and page departure. Keep selected row only as the picker's current
    // information; host supplies the cleared row separately when appropriate.
    void invalidate() {
        result_.reset();
        if (job_) job_->stop.request_stop();
        present();
    }
    void visibilityChanged() override {
        if (!isShowing()) invalidate();
        else present();
    }
    void parentHierarchyChanged() override {
        if (!isShowing()) invalidate();
        else present();
    }
    void resized() override {
        auto r=getLocalBounds().reduced(8,4);
        auto head=r.removeFromTop(27);
        check_.setBounds(head.removeFromRight(127));
        title_.setBounds(head);
        currentInput_.setBounds(r.removeFromTop(19));
        state_.setBounds(r.removeFromTop(20));
        scope_.setBounds(r.removeFromTop(20));
    }

private:
    struct Job {
        std::stop_source stop;
        winMicPrivacy::Status answer{winMicPrivacy::Status::unknown};
        std::atomic<unsigned> launch{}; // 0 waiting, 1 detached, 2 start failed
        std::atomic_bool done{};
    };

    static juce::String t(const char* s) {return juce::String::fromUTF8(s);}
    static juce::String status(winMicPrivacy::Status s) {
        using S=winMicPrivacy::Status;
        switch (s) {
            case S::allowed: return t("系统状态：已允许本应用（不是设备授权）");
            case S::userPromptRequired: return t("系统状态：需要用户授权（本检查未弹窗）");
            case S::denied: return t("系统状态：麦克风权限已拒绝");
            case S::notDeclared: return t("系统状态：应用未声明麦克风能力");
            case S::unsupported: return t("系统状态：此 Windows 或应用身份不支持查询");
            default: return t("系统状态：无法确认");
        }
    }
    void present() {
        const auto clean=selected_.label.isEmpty()?t("已选择一个输入"):selected_.label;
        currentInput_.setText(selected_.inputRow?t("当前输入：")+clean+
            t("（只作显示）"):t("当前未选择输入；仍可检查系统状态。"),juce::dontSendNotification);
        currentInput_.setTooltip(currentInput_.getText());
        const auto text=!reader_?t("当前构建未启用系统权限检查。"):job_?
            (job_->stop.stop_requested()?t("旧检查已取消，等待读取结束。"):t("正在读取系统状态…")):
            (result_?status(*result_):t("系统状态：尚未检查"));
        state_.setText(text,juce::dontSendNotification);
        state_.setTooltip(text);
        check_.setEnabled(bool(reader_) && !job_ && isShowing());
    }
    void check() {
        if (!reader_ || job_ || !isShowing()) return;
        result_.reset();
        try {
            auto work=std::make_shared<Job>();
            // Synchronous system APIs cannot safely be interrupted. The
            // worker owns only an immutable provider copy and its Job; it
            // never invokes JUCE or references the widget. UI polls locally.
            std::thread read([work,provider=reader_] {
                // Don't attach the worker to JUCE's Windows input queue.
                // Also don't enter the provider until detaching succeeded.
                work->launch.wait(0,std::memory_order_acquire);
                if (work->launch.load(std::memory_order_acquire)!=1) return;
                const auto cancel=work->stop.get_token();
                if (!cancel.stop_requested()) {
                    winMicPrivacy::ExplicitCheck explicitClick(true);
                    try { work->answer=provider(explicitClick,cancel); } catch(...) {}
                }
                work->done.store(true,std::memory_order_release);
            });
            try {
                read.detach();
            } catch(...) {
                work->launch.store(2,std::memory_order_release);
                work->launch.notify_one();
                if (read.joinable()) read.join(); // no system read can have started
                throw;
            }
            job_=work;
            work->launch.store(1,std::memory_order_release);
            work->launch.notify_one();
            startTimerHz(25);
        } catch (...) { result_=winMicPrivacy::Status::unknown; }
        present();
    }
    void timerCallback() override {
        if (!job_ || !job_->done.load(std::memory_order_acquire)) return;
        if (isShowing() && !job_->stop.stop_requested()) result_=job_->answer;
        job_.reset();
        stopTimer();
        present();
    }

    Reader reader_;
    Selection selected_;
    std::shared_ptr<Job> job_;
    std::optional<winMicPrivacy::Status> result_;
    juce::Label title_,currentInput_,state_,scope_;
    juce::TextButton check_;
};
}
