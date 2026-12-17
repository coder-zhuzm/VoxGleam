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
        status_.setComponentID("mac.backing.status");
        prepare_.setComponentID("mac.backing.prepare");
        play_.setComponentID("mac.backing.play");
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
        const auto& transport=status.state.transport;
        const bool cached=armed && status.state.totalFrames && !transport.retiring;
        const bool ready=cached && !status.loading;
        const bool controllable=ready && status.mounted && !transport.stopPending && !pending;
        prepare_.setButtonText(cached && wavSelected() && !selectedIsMounted(status)?t("换入 WAV"):t("准备 WAV"));
        prepare_.setEnabled(armed && wavSelected() && !status.loading && !transport.retiring && !pending);
        play_.setEnabled(controllable);
        stop_.setEnabled(ready);
        seek_.setEnabled(controllable && status.state.totalFrames>1);
        loop_.setEnabled(controllable);
        // Repeated snapshots should not take over a local in-progress drag.
        if (!seek_.isMouseButtonDown()) {
            const auto limit=static_cast<double>(std::max<std::size_t>(1,status.state.totalFrames?status.state.totalFrames-1:0));
            seek_.setRange(0,limit,1);
            seek_.setValue(std::min(limit,static_cast<double>(status.state.transport.frame)),juce::dontSendNotification);
        }
        if (!ready) loop_.setToggleState(false,juce::dontSendNotification);
        const auto label=describe(status,armed,cached);
        status_.setText(label,juce::dontSendNotification);
        status_.setDescription(label);
        status_.setTooltip(label);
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
    static juce::String leaf(const std::shared_ptr<const voxgleam::rack::BackingPreview>& preview) {
        if(!preview) return {};
        const auto name=preview->source.filename().u8string();
        return t(reinterpret_cast<const char*>(name.c_str())).replaceCharacters("\r\n\t","   ");
    }
    bool selectedIsMounted(const Workflow::View& v) const {
        return selected_ && v.mounted && selected_->source==v.mounted->source &&
               selected_->info.revision==v.mounted->info.revision;
    }
    juce::String describe(const Workflow::View& v,bool armed,bool cached) const {
        using Preparation=Workflow::Preparation;
        const auto selected=leaf(selected_);
        if(!armed) {
            if(selected.isEmpty()) return t("先在机架工作台导入 WAV");
            return selected+(wavSelected()?t(" · 请先确认同设备耳返"):t(" · 仅预览，实时播放仅支持 WAV"));
        }
        const auto active=leaf(v.mounted);
        const auto target=leaf(v.target);
        const auto& tr=v.state.transport;
        const auto actual=tr.stopPending?t(" · 等待停播确认"):
            tr.callbackPlaying?t(" · 正在播放"):t(" · 已停止，手动播放");
        const auto loaded=active.isEmpty()?t("已加载伴奏（名称未确认）"):t("已加载：")+active;
        if(v.preparation==Preparation::rejected) {
            auto text=t("未换入：")+target;
            if(!cached) return text+t(" ｜ 当前没有可播伴奏");
            if(active.isEmpty()) return text+t(" ｜ 当前伴奏来源未确认，请重新准备");
            return text+t(" ｜ 保留：")+active+actual;
        }
        if(v.preparation==Preparation::retiring) return t("正在换入：")+target+t(" ｜ 等待旧伴奏释放");
        if(v.preparation==Preparation::waitingStop) return t("已读取：")+target+t(" ｜ 等待旧伴奏停止");
        if(v.preparation==Preparation::reading) {
            return t("正在读取：")+target+(cached?t(" ｜ ")+loaded+
                    ((tr.stopPending||tr.callbackPlaying)?t(" · 正在停止"):t(" · 保持停止")):juce::String{});
        }
        if(cached) {
            if(active.isEmpty()) return loaded+t(" · 请重新准备");
            if(!selectedIsMounted(v) && selected.isNotEmpty())
                return loaded+actual+(wavSelected()?t(" ｜ 待准备："):t(" ｜ 仅预览："))+selected;
            return loaded+actual;
        }
        if(selected.isEmpty()) return t("先在机架工作台导入 WAV");
        return selected+(wavSelected()?t(" · 待准备"):t(" · 仅预览，实时播放仅支持 WAV"));
    }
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
