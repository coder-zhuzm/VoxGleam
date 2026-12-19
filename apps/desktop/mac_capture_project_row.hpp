// SPDX-License-Identifier: MIT
#pragma once
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
#include "apps/desktop/mac_capture_project_selection.hpp"
#include "apps/desktop/timeline_project_executor.hpp"
#include <juce_gui_basics/juce_gui_basics.h>

namespace voxgleam::desktop::mac_capture_project_selection {
#if defined(__APPLE__)
[[nodiscard]] inline std::optional<boot::r::Key> selectedVolume(int exactDirectory) noexcept {
    struct stat a{},b{};
    if(!boot::fd::privateDirectory(exactDirectory,a))return {};
    struct attrlist attr{};
    attr.bitmapcount=ATTR_BIT_MAP_COUNT;
    attr.volattr=ATTR_VOL_INFO|ATTR_VOL_UUID;
    struct Result {std::uint32_t bytes{};boot::r::Key uuid{};} observed;
    static_assert(sizeof(Result)==20 && offsetof(Result,uuid)==4);
    if(::fgetattrlist(exactDirectory,&attr,&observed,sizeof(observed),0)!=0 ||
       observed.bytes!=sizeof(observed) || !boot::r::detail::nonzero(observed.uuid) ||
       !boot::fd::privateDirectory(exactDirectory,b) || !boot::fd::same(a,b))return {};
    return observed.uuid;
}
#endif

class Row final : public juce::Component {
public:
    using MayChange=std::function<bool()>;
    using OpenExisting=std::function<boot::Result(std::stop_token)>;
    Row() {
        source_.setComponentID("raw.project.select");
        clear_.setComponentID("raw.project.clear");
        status_.setComponentID("raw.project.status");
        source_.onClick=[this]{select();};
        clear_.setButtonText(text("取消关联"));
        clear_.onClick=[this] {
            if(!available())return;
            retract();refresh();changed();
        };
        status_.setMinimumHorizontalScale(.76f);
        addAndMakeVisible(source_);addAndMakeVisible(clear_);addAndMakeVisible(status_);
        refresh();
    }
    ~Row() override {leave();}
    MayChange mayChange;
    OpenExisting openExisting;
    std::function<void()> onGateChanged;

    [[nodiscard]] bool enter() {
        lastError_={};write_.reset();saved_=false;
        const bool entered=choice_.enter();
        refresh();
        return entered;
    }
    void leave() noexcept {
        if (running_)running_->request_stop();
        running_.reset();choice_.leave();prompt_.reset();write_.reset();saved_=false;
    }
    [[nodiscard]] bool authorized() const noexcept {return choice_.ready();}
    void recordReceipt(std::optional<link::c::Write> write,bool isSaved,bool transportSettled) {
        if(transportSettled)choice_.settled();
        write_=write;saved_=isSaved;refresh();
    }
    [[nodiscard]] std::optional<link::Context> record(Id intent,const boot::r::Key& verifiedVolume) noexcept {
        if(!isShowing())return {};
        return choice_.issue(intent,verifiedVolume,boot::detail::randomKey);
    }
#if defined(VOXGLEAM_BUILD_MAC_CAPTURE_PROJECT_FIXTURE)
    template<class NewKey>
    [[nodiscard]] std::optional<link::Context> fixtureRecord(Id intent,const boot::r::Key& verifiedVolume,NewKey&& make) noexcept {
        if(!isShowing())return {};
        return choice_.issue(intent,verifiedVolume,std::forward<NewKey>(make));
    }
#endif
    void refresh() {
        const auto phase=choice_.phase();
        const bool editable=available();
        source_.setButtonText(text("选择已有剪辑工作区"));
        source_.setEnabled(editable && phase==Phase::empty && bool(openExisting));
        clear_.setEnabled(editable && phase!=Phase::away && phase!=Phase::empty && phase!=Phase::review);
        auto status=lastError_;
        if (phase==Phase::loading) status=text("正在核对已创建的工作区…");
        else if (phase==Phase::review) status=text("请确认关联当前工作区。");
        else if (phase==Phase::selected) {
            using W=link::c::Write;
            if(saved_ && write_==W::stored)status=text("双轨已保存并登记到剪辑工作区。");
            else if(saved_ && write_==W::syncUnconfirmed)status=text("双轨已保存，登记未确认落盘。请在剪辑工作区核对。");
            else if(saved_)status=text("双轨已保存，未确认登记。不要覆盖原录音。");
            else status=text("已关联剪辑工作区。仅在完整保存后登记。");
        } else if(status.isEmpty()) status=text("录音前请确认使用已创建的剪辑工作区。");
        status_.setText(status,juce::dontSendNotification);
    }
    void resized() override {
        auto area=getLocalBounds();
        source_.setBounds(area.removeFromLeft(std::min(170,area.getWidth())).reduced(3,2));
        clear_.setBounds(area.removeFromLeft(std::min(96,area.getWidth())).reduced(3,2));
        status_.setBounds(area.reduced(4,1));
    }
private:
    static juce::String text(const char* s){return juce::String::fromUTF8(s);}
    [[nodiscard]] bool available() const noexcept try {
        return isShowing() && mayChange && mayChange();
    } catch(...) {return false;}
    void changed(){if(onGateChanged)onGateChanged();}
    void retract() noexcept {
        if(running_)running_->request_stop();
        running_.reset();choice_.discard();write_.reset();saved_=false;lastError_={};
    }
    void select() {
        if(!available() || !openExisting || prompt_ || juce::Component::getCurrentlyModalComponent())return;
        const auto ticket=choice_.begin(true);
        if(!ticket)return;
        lastError_={};
        try {
            if(!worker_)worker_=std::make_unique<timeline_project_executor::Serial>();
            running_.emplace();
            const auto stop=running_->get_token();
            auto call=openExisting;
            if(!worker_->queue()([safe=SafePointer<Row>(this),t=*ticket,stop,call=std::move(call)] {
                if(stop.stop_requested())return;
                boot::Result result;
                try {result=call(stop);}catch(...){}
                juce::MessageManager::callAsync([safe,t,stop,result=std::move(result)]() mutable {
                    if(safe && !stop.stop_requested())safe->found(t,std::move(result));
                });
            })) throw std::runtime_error("workspace worker unavailable");
        } catch(...) {retract();lastError_=text("无法读取已创建的工作区。");}
        refresh();changed();
    }
    void found(Ticket ticket,boot::Result result) {
        if(ticket!=choice_.pending() || !running_)return;
        running_.reset();
        if(!available()) {retract();refresh();changed();return;}
        if(result.status!=boot::Status::ready || !choice_.reviewed(ticket,std::move(result.project))) {
            retract();
            lastError_=text(result.status==boot::Status::missing
                ?"没有已创建的剪辑工作区。请在剪辑工程试装版先创建。"
                :"未能验证已创建的工作区，不能关联。");
            refresh();changed();return;
        }
        try {
            juce::String suffix;
            const auto* key=choice_.shownId();
            constexpr char hex[]="0123456789abcdef";
            if(key)for(std::size_t i=key->size()-4;i<key->size();++i)
                suffix<<juce::String::charToString(hex[(*key)[i]>>4])<<juce::String::charToString(hex[(*key)[i]&15]);
            prompt_=std::make_unique<juce::AlertWindow>(text("关联工作区 ")+suffix,
                text("本次进入录音页期间，完整保存的干湿轨将尝试登记到这个工作区。不会启动录音。"),
                juce::MessageBoxIconType::QuestionIcon,this);
            prompt_->setComponentID("raw.project.confirm");
            prompt_->addButton(text("确认关联"),1);
            prompt_->addButton(text("不关联"),0,juce::KeyPress(juce::KeyPress::escapeKey));
            prompt_->enterModalState(true,juce::ModalCallbackFunction::create(
              [safe=SafePointer<Row>(this),ticket](int completion) {
                // Callback carries the exact reviewed approval ticket, never
                // the current result from another background request.
                juce::MessageManager::callAsync([safe,ticket,completion] {
                    if(!safe || ticket!=safe->choice_.pending() || !safe->prompt_)return;
                    safe->prompt_.reset();
                    if(completion!=1 || !safe->available() || !safe->choice_.approve(ticket,true))safe->retract();
                    safe->refresh();safe->changed();
                });
              }),false);
        } catch(...) {prompt_.reset();retract();lastError_=text("无法打开关联确认。");}
        refresh();changed();
    }

    Owner choice_;
    std::unique_ptr<timeline_project_executor::Serial> worker_;
    std::optional<std::stop_source> running_;
    std::optional<link::c::Write> write_;
    bool saved_{};
    juce::String lastError_;
    juce::TextButton source_,clear_;
    juce::Label status_;
    std::unique_ptr<juce::AlertWindow> prompt_;
};
}
#endif
