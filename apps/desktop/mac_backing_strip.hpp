#pragma once
#include "core/rack/coreaudio_backing_workflow.hpp"
#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>

namespace desktop {
class MacBackingStrip final : public juce::Component {
public:
    using Workflow=voxgleam::rack::core_audio::BackingWorkflow;
    enum class Intent { prepare, play, stop, seek, loop };
    std::function<void(Intent,std::size_t,bool)> onIntent;

    MacBackingStrip() {
        for (juce::Component* control : std::array<juce::Component*,6>{
                &status_,&prepare_,&play_,&stop_,&seek_,&loop_}) addAndMakeVisible(control);
        prepare_.setButtonText(t("准备 WAV")); play_.setButtonText(t("播伴奏"));
        stop_.setButtonText(t("停伴奏")); loop_.setButtonText(t("循环"));
        seek_.setTitle(t("定位伴奏；定位后需要重新点播放"));
        seek_.setTextBoxStyle(juce::Slider::NoTextBox,false,0,0);
        prepare_.onClick=[this]{ emit(Intent::prepare); };
        play_.onClick=[this]{ emit(Intent::play); };
        stop_.onClick=[this]{ emit(Intent::stop); };
        seek_.onDragEnd=[this]{ emit(Intent::seek,static_cast<std::size_t>(seek_.getValue())); };
        seek_.onValueChange=[this] {
            if (!seek_.isMouseButtonDown()) emit(Intent::seek,static_cast<std::size_t>(seek_.getValue()));
        };
        loop_.onClick=[this]{ emit(Intent::loop,0,loop_.getToggleState()); };
        status_.setMinimumHorizontalScale(.8f);
        show({},false);
    }
    void selection(std::shared_ptr<const voxgleam::rack::BackingPreview> wave) {
        selected_=std::move(wave);
        loop_.setToggleState(false,juce::dontSendNotification);
        show({},false);
    }
    [[nodiscard]] auto selected() const { return wavSelected()?selected_:nullptr; }
    [[nodiscard]] bool wavSelected() const {
        if (!selected_) return false;
        return juce::String::fromUTF8(selected_->source.extension().string().c_str()).equalsIgnoreCase(".wav");
    }
    void show(Workflow::View status,bool allowed,bool pending=false) {
        const bool armed=allowed && bool(status.state.key);
        const bool ready=armed && !status.loading && status.state.totalFrames &&
            !status.state.transport.retiring;
        prepare_.setEnabled(armed && wavSelected() && !status.loading && !pending);
        play_.setEnabled(ready && !status.state.transport.stopPending && !pending);
        stop_.setEnabled(ready);
        seek_.setEnabled(ready && status.state.totalFrames>1 && !pending);
        loop_.setEnabled(ready && !status.state.transport.stopPending && !pending);
        // Repeated snapshots should not take over a local in-progress drag.
        if (!seek_.isMouseButtonDown()) {
            const auto limit=static_cast<double>(std::max<std::size_t>(1,status.state.totalFrames?status.state.totalFrames-1:0));
            seek_.setRange(0,limit,1);
            seek_.setValue(std::min(limit,static_cast<double>(status.state.transport.frame)),juce::dontSendNotification);
        }
        if (!ready) loop_.setToggleState(false,juce::dontSendNotification);
        auto label=t("先在机架工作台导入 WAV");
        if (selected_) {
            const auto name=selected_->source.filename().u8string();
            label=juce::String::fromUTF8(reinterpret_cast<const char*>(name.c_str()))+t(" · ");
            if (!wavSelected()) label+=t("仅预览 · 实时播放仅支持 WAV");
            else if (status.failed) label+=t("读取失败或租约已变");
            else if (status.loading) label+=t("后台准备中 · 不播放");
            else if (!armed) label+=t("先确认同设备耳返");
            else if (!ready) label+=t("待准备");
            else if (status.state.transport.stopPending) label+=t("等待停播回执");
            else if (status.state.transport.callbackPlaying) label+=t("回调进行中");
            else label+=t("已准备 · 手动播放");
        }
        status_.setText(label,juce::dontSendNotification);
    }
    void resized() override {
        auto r=getLocalBounds().reduced(8,2);
        status_.setBounds(r.removeFromTop(22));
        auto row=r.removeFromTop(30);
        prepare_.setBounds(row.removeFromLeft(86));
        play_.setBounds(row.removeFromLeft(78));
        stop_.setBounds(row.removeFromLeft(76));
        loop_.setBounds(row.removeFromLeft(64));
        seek_.setBounds(row.reduced(5,2));
    }
private:
    static juce::String t(const char* s){return juce::String::fromUTF8(s);}
    void emit(Intent a,std::size_t frame=0,bool actual=false) {
        if (onIntent) onIntent(a,frame,actual);
    }
    juce::Label status_;
    juce::TextButton prepare_,play_,stop_;
    juce::Slider seek_;
    juce::ToggleButton loop_;
    std::shared_ptr<const voxgleam::rack::BackingPreview> selected_;
};
}
