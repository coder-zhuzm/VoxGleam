// SPDX-License-Identifier: MIT
// Optional pilot only. No application mounts this component by default.
#pragma once
#if (defined(VOXGLEAM_ENABLE_MAC_TIMELINE_PROJECT_CLIP_CONTROLS) && VOXGLEAM_ENABLE_MAC_TIMELINE_PROJECT_CLIP_CONTROLS) || \
    (defined(VOXGLEAM_ENABLE_MAC_TIMELINE_PROJECT_PILOT) && VOXGLEAM_ENABLE_MAC_TIMELINE_PROJECT_PILOT)
#include "apps/desktop/timeline_clip_edit_intents.hpp"
#include <juce_gui_basics/juce_gui_basics.h>

namespace voxgleam::desktop::timeline_clip_edit {
class Controls final : public juce::Component {
public:
    using Completion=std::function<void(std::optional<timeline::Status>)>;
    struct Host {
        // Pure owner-thread projection. No filesystem, worker wait or device.
        std::function<Snapshot()> current;
        // Called on the GUI thread: enqueue only and return promptly. The
        // worker compares complete scope and exact verified media, republishes,
        // then calls completion on the GUI thread. False means not queued.
        std::function<bool(Intent,Completion)> enqueue;
    };
    static constexpr int preferredHeight=166;

    explicit Controls(Host host):host_(std::move(host)) {
        picker_.setComponentID("timeline.edit.clip");
        picker_.setTitle(utf("选择剪辑片段"));
        picker_.setTextWhenNothingSelected(utf("选择剪辑片段"));
        picker_.onChange=[this]{defaults();updateButtons();};
        auto field=[this](juce::TextEditor& input,const char* id,const char* name){
            input.setComponentID(id); input.setTitle(utf(name));
            input.setTextToShowWhenEmpty(utf(name),juce::Colours::grey);
            input.onTextChange=[this]{updateButtons();};
            addAndMakeVisible(input);
        };
        field(cut_,"timeline.edit.split-frame","分割帧");
        field(begin_,"timeline.edit.trim-begin","起始帧（含）");
        field(end_,"timeline.edit.trim-end","结束帧（不含）");
        const auto caption=[this](juce::Label& label,const char* text){
            label.setText(utf(text),juce::dontSendNotification);addAndMakeVisible(label);
        };
        caption(cutLabel_,"分割帧");
        caption(beginLabel_,"起始帧");
        caption(endLabel_,"结束帧");
        auto button=[this](juce::TextButton& b,const char* id,const char* name,Command operation){
            b.setComponentID(id);b.setButtonText(utf(name));
            b.onClick=[this,operation]{submit(operation);};
            addAndMakeVisible(b);
        };
        button(split_,"timeline.edit.split","分割",Command::split);
        button(trim_,"timeline.edit.trim","保留区间",Command::trim);
        button(undo_,"timeline.edit.undo","撤销",Command::undo);
        units_.setComponentID("timeline.edit.units");
        status_.setComponentID("timeline.edit.status");
        addAndMakeVisible(picker_);addAndMakeVisible(units_);addAndMakeVisible(status_);
        refresh();
    }

    void resized() override {
        auto area=getLocalBounds().reduced(4);
        units_.setBounds(area.removeFromTop(22));
        picker_.setBounds(area.removeFromTop(30).reduced(2));
        auto splitRow=area.removeFromTop(30);
        split_.setBounds(splitRow.removeFromRight(84).reduced(2));
        cutLabel_.setBounds(splitRow.removeFromLeft(54));
        cut_.setBounds(splitRow.reduced(2));
        auto trimRow=area.removeFromTop(30);
        auto beginArea=trimRow.removeFromLeft(trimRow.getWidth()/2);
        beginLabel_.setBounds(beginArea.removeFromLeft(54));
        begin_.setBounds(beginArea.reduced(2));
        endLabel_.setBounds(trimRow.removeFromLeft(54));
        end_.setBounds(trimRow.reduced(2));
        auto actions=area.removeFromTop(28);
        undo_.setBounds(actions.removeFromRight(84).reduced(2));
        trim_.setBounds(actions.removeFromRight(84).reduced(2));
        status_.setBounds(area.reduced(2));
    }

    // Host calls on media/project/revision or readiness changes. Abandon all
    // typed coordinates on a changed projection; never rebind a draft.
    void refresh() {
        Snapshot next;
        if(!retired_ && host_.current && host_.enqueue) {
            try {next=host_.current();} catch(...) {}
        }
        if(next!=painted_) {
            const auto prior=(next.owner==painted_.owner && next.view.instance==painted_.view.instance &&
                next.view.project==painted_.view.project && next.view.media==painted_.view.media)?selected():Id{};
            painted_=std::move(next);
            picker_.clear(juce::dontSendNotification);ids_.clear();
            if(enabled(painted_)) for(const auto& clip:painted_.clips) {
                const auto p=placement(clip);if(!p)continue;
                ids_.push_back(clip.id);
                picker_.addItem("#"+number(clip.id)+"  ["+number(p->begin)+", "+number(p->end)+")",
                                static_cast<int>(ids_.size()));
                if(clip.id==prior) picker_.setSelectedId(static_cast<int>(ids_.size()),juce::dontSendNotification);
            }
            defaults();
            status_.setText({},juce::dontSendNotification);
        }
        const auto hz=enabled(painted_)?utf(" · ")+juce::String(painted_.rate)+" Hz":juce::String{};
        units_.setText(utf("时间轴帧（非秒；结束帧不含）")+hz,juce::dontSendNotification);
        updateButtons();
    }
    void retire() noexcept {retired_=true;try {refresh();} catch(...) {}}

private:
    static juce::String utf(const char* s) {return juce::String::fromUTF8(s);}
    static juce::String number(Id n){return juce::String(static_cast<juce::uint64>(n));}
    static std::string digits(const juce::TextEditor& field) {
        const auto text=field.getText();
        return text.length()<=20?text.toStdString():std::string{};
    }
    [[nodiscard]] Id selected() const noexcept {
        const auto row=picker_.getSelectedId();
        return row>0 && static_cast<std::size_t>(row)<=ids_.size()?ids_[static_cast<std::size_t>(row-1)]:0;
    }
    void defaults() {
        cut_.setText({},false);
        const auto id=selected();draftClip_=id;
        const auto clip=std::ranges::find(painted_.clips,id,&Clip::id);
        const auto p=clip==painted_.clips.end()?std::optional<Range>{}:placement(*clip);
        begin_.setText(p?number(p->begin):juce::String{},false);
        end_.setText(p?number(p->end):juce::String{},false);
    }
    [[nodiscard]] std::optional<Intent> intent(Command cmd) const {
        if(retired_ || applying_ || serial_==timeline::maxFrame)return {};
        if(cmd!=Command::undo && selected()!=draftClip_)return {}; // a queued picker notification hasn't refreshed the draft
        if(cmd==Command::split)return makeIntent(painted_,cmd,draftClip_,digits(cut_));
        if(cmd==Command::trim)return makeIntent(painted_,cmd,draftClip_,digits(begin_),digits(end_));
        return makeIntent(painted_,cmd);
    }
    void updateButtons() {
        picker_.setEnabled(enabled(painted_) && !applying_ && !ids_.empty());
        const auto fields=picker_.isEnabled() && selected()!=0;
        cut_.setEnabled(fields);begin_.setEnabled(fields);end_.setEnabled(fields);
        split_.setEnabled(bool(intent(Command::split)));trim_.setEnabled(bool(intent(Command::trim)));
        undo_.setEnabled(bool(intent(Command::undo)));
    }
    void submit(Command cmd) {
        if(!isShowing() || !host_.enqueue)return;
        auto gesture=intent(cmd);if(!gesture)return;
        juce::Component::SafePointer<Controls> safe(this);
        const auto serial=++serial_;
        applying_=true;updateButtons();
        bool queued=false;
        try {
            auto enqueue=host_.enqueue;
            queued=enqueue(*gesture,[safe,serial](std::optional<timeline::Status> outcome){
                if(safe)safe->finish(serial,outcome);
            });
        } catch(...) {}
        if(!queued && safe)safe->finish(serial,std::nullopt);
    }
    void finish(Id serial,std::optional<timeline::Status> result) {
        if(retired_ || !applying_ || serial!=serial_)return;
        applying_=false;refresh();
        status_.setText(utf(message(result)),juce::dontSendNotification);
    }
    static const char* message(std::optional<timeline::Status> result) noexcept {
        using S=timeline::Status;
        if(!result)return "工程忙或暂不可编辑，未修改。";
        switch(*result) {
            case S::ok:return "已编辑，尚未保存。";
            case S::unchanged:return "未改变片段。";
            case S::staleRevision:return "工程已更新，请重新选择。";
            case S::sourceUnavailable:return "素材已变化，未修改。";
            case S::nothingToUndo:return "没有可撤销的操作。";
            case S::limit:return "已达到剪辑上限。";
            default:return "无法执行该剪辑，未修改。";
        }
    }

    Host host_;
    Snapshot painted_;
    std::vector<Id> ids_;
    Id draftClip_{},serial_{};
    bool retired_{},applying_{};
    juce::ComboBox picker_;
    juce::TextEditor cut_,begin_,end_;
    juce::TextButton split_,trim_,undo_;
    juce::Label units_,status_,cutLabel_,beginLabel_,endLabel_;
};
} // namespace voxgleam::desktop::timeline_clip_edit
#endif
