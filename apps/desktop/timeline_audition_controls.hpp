// SPDX-License-Identifier: MIT
// Standalone preview controls. No application mounts these by default.
#pragma once
#if defined(VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_CONTROLS) && VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_CONTROLS
#include "apps/desktop/timeline_audition_intent.hpp"
#include <juce_gui_basics/juce_gui_basics.h>

namespace voxgleam::desktop::timeline_audition {
class Controls final : public juce::Component {
public:
    using Completion=std::function<void(wet::Preview)>; // callable on worker; posts to GUI
    struct Host {
        // Same owner/active selection/device-independent timeline projection
        // as the editor. All ports return promptly, with no native I/O on the
        // GUI thread. No port calls back synchronously into these controls.
        std::function<Snapshot()> current;
        // Queue offline wet::preview against a live, serialized Observation.
        // Read-only, no device, file write or transport side effect.
        std::function<bool(Ticket,Completion)> render;
        // Queue *silent* staging: verify ticket and exact Authority against
        // the current serialized owner. No seek, play, start/open device or
        // other output selection. Publish a matching transport projection
        // after successful staging, or rejected when it cannot be staged.
        std::function<bool(Ticket,wet::Preview)> stage;
        // Queue an explicit gesture. Recheck token, selection, rate and
        // leased authority before applying. Play starts from observedPlayhead
        // only if it is still current and strictly inside the selected window.
        // Play must use only the already approved transport (never a default
        // fallback), stop at the exclusive end, and never loop/reset. Seek
        // changes the SAME shared timeline position, without starting audio.
        // Pause never moves that position. Consume each nonzero gesture ID
        // once for this exact ticket, even on rejection. Never dispatch a
        // zero (passive paint) gesture. Success is only the owner projection.
        std::function<bool(Command)> command;
        // Retire only this ticket. Stop and drop its staged content even if
        // an old command is queued. Tokens are poll-only (no blocking stop
        // callbacks). Host also enforces cancellation/scope changes itself.
        std::function<void(Ticket)> discard;
    };
    static constexpr int preferredHeight=92;
    explicit Controls(Host host):host_(std::move(host)),visibility_(*this) {
        frames_.setComponentID("timeline.audition.frames");
        status_.setComponentID("timeline.audition.status");
        addAndMakeVisible(frames_);addAndMakeVisible(status_);
        button(prepare_,"timeline.audition.prepare","准备试听",[this]{prepare();});
        button(begin_,"timeline.audition.begin","到选区起点",[this]{send(Operation::seekBegin);});
        button(play_,"timeline.audition.play","播放",[this]{send(Operation::play);});
        button(pause_,"timeline.audition.pause","暂停",[this]{send(Operation::pause);});
        button(cancel_,"timeline.audition.cancel","取消试听",[this]{stop();});
        refresh();
    }
    ~Controls() override {retired_=true;abandon(Notice::cancelled);}
    void resized() override {
        auto area=getLocalBounds().reduced(4);
        frames_.setBounds(area.removeFromTop(24));
        auto row=area.removeFromTop(32);
        auto place=[&](juce::Button& b,int width){b.setBounds(row.removeFromLeft(width).reduced(2));};
        place(prepare_,84);place(begin_,96);place(play_,55);place(pause_,55);place(cancel_,84);
        status_.setBounds(area);
    }
    // Host calls when a selection, edit, media, transport, or shared timeline
    // cursor changes. Refresh never enqueues work or begins playback.
    void refresh() {
        Snapshot seen{};
        if(available()) {
            try {seen=host_.current();} catch(...) {}
        }
        if(discard(state_.refresh(std::move(seen))))commandRefused_=false;
        update();
    }
    void retire() noexcept {
        retired_=true;abandon(Notice::cancelled);
        try {refresh();} catch(...) {}
    }
private:
    class Visibility final:public juce::ComponentMovementWatcher {
    public:
        explicit Visibility(Controls& owner):juce::ComponentMovementWatcher(&owner),owner_(owner) {}
    private:
        void componentMovedOrResized(bool,bool) override {}
        void componentPeerChanged() override {
            if(owner_.state_.busy())owner_.abandon(Notice::changed);
            owner_.refresh();
        }
        void componentVisibilityChanged() override {owner_.refresh();}
        Controls& owner_;
    };
    static juce::String utf(const char* s){return juce::String::fromUTF8(s);}
    static juce::String n(Frame f){return juce::String(static_cast<juce::uint64>(f));}
    template<class Fn>
    void button(juce::TextButton& b,const char* id,const char* label,Fn fn) {
        b.setComponentID(id);b.setButtonText(utf(label));b.onClick=std::move(fn);addAndMakeVisible(b);
    }
    [[nodiscard]] bool available() const noexcept {
        return !retired_ && isShowing() && host_.current && host_.render && host_.stage &&
            host_.command && host_.discard;
    }
    bool discard(std::optional<Ticket> ticket) noexcept {
        if(!ticket)return false;
        try {if(host_.discard)host_.discard(std::move(*ticket));}catch(...) {}
        return true;
    }
    void abandon(Notice why) noexcept {(void)discard(state_.cancel(why));}
    void stop() {commandRefused_=false;abandon(Notice::cancelled);refresh();}
    [[nodiscard]] bool sameAfterRefresh() {
        // A press on an outdated UI projection cannot authorize a newly
        // painted selection. Ordinary shared playhead changes are allowed.
        const auto old=state_.snapshot();
        refresh();
        return available() && sameSelection(old,state_.snapshot());
    }
    void prepare() {
        if(!sameAfterRefresh())return;
        commandRefused_=false;
        std::optional<Ticket> ticket;
        try {ticket=state_.begin();} catch(...) {abandon(Notice::busy);}
        if(!ticket){update();return;}
        update();
        bool queued=false;
        try {
            queued=host_.render(*ticket,[safe=juce::Component::SafePointer<Controls>(this),t=*ticket](wet::Preview result) noexcept {
                if(t.stop.stop_requested())return;
                try {
                    (void)juce::MessageManager::callAsync([safe,t,r=std::move(result)]() mutable {
                        if(safe)safe->rendered(t,std::move(r));
                    });
                } catch(...) {} // shutdown/failed post leaves Cancel available, never stages
            });
        } catch(...) {}
        if(!queued){(void)discard(state_.fail(*ticket,Notice::busy));update();}
    }
    void rendered(const Ticket& ticket,wet::Preview result) {
        refresh();
        if(!available())return;
        auto outcome=state_.complete(ticket,result);
        (void)discard(std::move(outcome.retired));
        if(outcome.stage) {
            bool queued=false;
            try {queued=host_.stage(ticket,std::move(result));}catch(...) {}
            if(!queued)(void)discard(state_.fail(ticket,Notice::transportRejected));
        }
        refresh();
    }
    void send(Operation op) {
        const auto displayed=state_.snapshot().playhead;
        if(!sameAfterRefresh() || (op==Operation::play && displayed!=state_.snapshot().playhead))return;
        const auto cmd=state_.issue(op);
        if(!cmd)return;
        bool queued=false;
        try {queued=host_.command(*cmd);}catch(...) {}
        commandRefused_=!queued;
        refresh();
    }
    void update() {
        const auto& s=state_.snapshot();
        const auto enabled=available();
        const auto selected=enabled && validSelection(s);
        prepare_.setEnabled(selected && !state_.busy());
        cancel_.setEnabled(enabled && state_.busy());
        begin_.setEnabled(selected && bool(state_.command(Operation::seekBegin)));
        play_.setEnabled(selected && bool(state_.command(Operation::play)));
        pause_.setEnabled(selected && bool(state_.command(Operation::pause)));
        const auto labels=selected?utf("选区 [")+n(s.window.extent.begin)+", "+n(s.window.extent.end)+
             utf(") · 播放头 ")+n(s.playhead)+utf(" 帧"):utf("请先在时间轴选择试听范围。");
        frames_.setText(labels,juce::dontSendNotification);
        status_.setText(utf(commandRefused_?"播放控制暂不可用。":message(state_.notice())),juce::dontSendNotification);
    }
    static const char* message(Notice n) noexcept {
        switch(n) {
            case Notice::idle:return "";
            case Notice::rendering:return "正在准备湿轨试听…";
            case Notice::staging:return "正在校验试听素材…";
            case Notice::ready:return "已准备。播放头在选区外时，可先定位到起点。";
            case Notice::playing:return "正在试听选区。";
            case Notice::changed:return "工程、素材或选区已变化，请重新准备。";
            case Notice::cancelled:return "已取消试听。";
            case Notice::unavailable:return "无法准备当前湿轨试听。";
            case Notice::invalid:return "无法使用当前选区。";
            case Notice::mixRejected:return "湿轨渲染未通过检查。";
            case Notice::transportRejected:return "当前试听传输不可用，未开始播放。";
            case Notice::busy:return "试听任务暂不可用。";
        }
        return "";
    }
    Host host_;
    State state_;
    juce::Label frames_,status_;
    juce::TextButton prepare_,begin_,play_,pause_,cancel_;
    bool retired_{},commandRefused_{};
    Visibility visibility_;
};
}
#endif
