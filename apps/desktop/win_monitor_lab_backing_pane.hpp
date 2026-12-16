#pragma once
#include "win_monitor_lab_backing.hpp"
#ifdef VOXGLEAM_WINDOWS_PAGE_HAS_BACKING
#include <juce_gui_basics/juce_gui_basics.h>
#include <chrono>
#include <functional>
#include <limits>
#include <utility>

namespace desktop {

class WinMonitorLabBackingPane final : public juce::Component {
    using Offer=win_monitor_lab::BackingOffer;
    static juce::String t(const char* s){return juce::String::fromUTF8(s);}
    using BedState=win_monitor_lab::bed::State;
    using Clock=std::chrono::steady_clock;
public:
    WinMonitorLabBackingPane() {
        addAndMakeVisible(note_);
        for(auto* b:{&choose_,&prepare_,&clear_,&play_,&stop_}) addAndMakeVisible(b);
        choose_.setButtonText(t("选 WAV")); choose_.setTitle(t("选择文件，不读取或播放"));
        prepare_.setButtonText(t("准备")); prepare_.setTitle(t("按已核对的输出采样率准备本地 PCM"));
        clear_.setButtonText(t("清除")); clear_.setTitle(t("清除未挂载的文件，不影响设备"));
        play_.setButtonText(t("审阅播放")); play_.setTitle(t("伴奏仅在当前有效耳机路由播放"));
        stop_.setButtonText(t("停伴奏")); stop_.setTitle(t("停止伴奏，不关闭麦克风或耳返设备"));
        play_.setColour(juce::TextButton::buttonColourId,juce::Colour(0xff23584a));
        note_.setFont(juce::Font(juce::FontOptions(12.5f)));
        note_.setMinimumHorizontalScale(.86f);
        choose_.onClick=[this]{pick();};
        prepare_.onClick=[this]{if (onPrepare && !selected_.empty()) onPrepare(selected_);};
        clear_.onClick=[this]{
            if(!editable()) return;
            selected_.clear(); name_.clear(); stage_.reset(); failed_=false; stopped_=false;
            signal(true);
        };
        play_.onClick=[this]{playClick();};
        stop_.onClick=[this]{stopBacking();};
        sync();
    }
    ~WinMonitorLabBackingPane() override { cancelChooser(); }
    // Owner and page use the same staged offer. Raw PCM stays in Lane.
    [[nodiscard]] std::shared_ptr<const Offer> offer() const noexcept {return stage_;}
    [[nodiscard]] bool picked() const noexcept {return !selected_.empty();}
    [[nodiscard]] bool chooserOpen() const noexcept {return static_cast<bool>(chooser_);}
    [[nodiscard]] bool canStart() const noexcept {
        // Don't guess what selected but unprepared means. Clear it explicitly
        // before an intentionally microphone-only audition.
        return !chooser_ && (!picked() ||
            (stage_ && stage_->lane->status().state==BedState::selected &&
             stage_->lane->status().pcmHeld));
    }
    void invalidatePrepared() {
        if(!active_ && !isolated_) {
            stage_.reset(); review_.reset(); failed_=false; stopped_=false;
        }
    }
    void setPrepared(std::shared_ptr<const Offer> stage,bool failed) {
        if(!active_ && !leaving_ && !isolated_) {
            stage_=(stage && stage->file==selected_) ? std::move(stage) : nullptr;
            failed_=failed;
            sync();
        }
    }
    void auditionBegan() {
        active_=true; stopped_=false; review_.reset();
    }
    void auditionEnded(bool closeUnknown) {
        active_=false; review_.reset();
        isolated_=closeUnknown;
        if(!closeUnknown) {
            // Native owner has returned either no acquisition or a verified
            // drain; never keep an offer to re-arm after this audition.
            stage_.reset();
        }
    }
    void stopForRoute() { if(active_) stopBacking(); }
    void leave() {
        leaving_=true; cancelChooser();
        if(active_) stopBacking();
        review_.reset();
    }
    void entered() {
        if(isolated_) return;
        leaving_=false; active_=false; selected_.clear(); name_.clear();
        review_.reset(); stage_.reset(); failed_=false; stopped_=false;
    }
    void update(bool idle,bool formatChecked,bool preparing) {
        idle_=idle; formatChecked_=formatChecked; preparing_=preparing;
        sync();
    }
    void tick() {
        if (review_ && (!currentReview() || Clock::now()>=expires_)) review_.reset();
        if(active_ || chooser_) sync();
    }
    void resized() override {
        auto r=getLocalBounds().reduced(8,4);
        auto controls=r.removeFromBottom(std::min(25,r.getHeight()*3/5));
        stop_.setBounds(controls.removeFromRight(72)); controls.removeFromRight(5);
        play_.setBounds(controls.removeFromRight(90)); controls.removeFromRight(5);
        clear_.setBounds(controls.removeFromRight(56)); controls.removeFromRight(5);
        prepare_.setBounds(controls.removeFromRight(66)); controls.removeFromRight(5);
        choose_.setBounds(controls.removeFromRight(75));
        note_.setBounds(r);
    }
    void paint(juce::Graphics& g) override {
        g.setColour(juce::Colour(0xff192226)); g.fillRoundedRectangle(getLocalBounds().toFloat(),8.f);
        g.setColour(juce::Colour(0xff2a393e)); g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(.5f),8.f,1.f);
    }
    std::function<void(std::filesystem::path)> onPrepare;
    std::function<void(bool)> onChanged; // true only for an accepted file edit

private:
    [[nodiscard]] bool editable() const noexcept {
        return idle_ && !chooser_ && !active_ && !leaving_ && !isolated_ && !preparing_;
    }
    void signal(bool changed=false) {
        sync();
        if(onChanged) onChanged(changed);
    }
    void cancelChooser() {
        if (chooser_) {
            if (chooserEpoch_!=std::numeric_limits<std::uint64_t>::max()) ++chooserEpoch_;
            chooser_.reset();
        }
    }
    void pick() {
        if(!editable() || chooserEpoch_==std::numeric_limits<std::uint64_t>::max()) return;
        const auto epoch=++chooserEpoch_;
        chooser_=std::make_unique<juce::FileChooser>(t("选择本地 WAV"),juce::File{},"*.wav");
        chooser_->launchAsync(juce::FileBrowserComponent::openMode|juce::FileBrowserComponent::canSelectFiles,
            [safe=juce::Component::SafePointer<WinMonitorLabBackingPane>(this),epoch](const juce::FileChooser& dialog) {
                if(!safe) return;
                const auto file=dialog.getResult();
                juce::MessageManager::callAsync([safe,file,epoch] {
                    if(!safe || !safe->chooser_ || safe->chooserEpoch_!=epoch) return;
                    safe->chooser_.reset();
                    if(!safe->editable()) {safe->signal();return;}
                    const bool accepted=file!=juce::File{};
                    if(accepted) {
                        safe->selected_=std::filesystem::path(file.getFullPathName().toWideCharPointer());
                        safe->name_=file.getFileName();
                        safe->stage_.reset();
                        safe->failed_=false; safe->stopped_=false;
                    } // Cancel preserves the existing selection/receipt.
                    safe->signal(accepted);
                });
            });
        signal(); // gate native start until the chooser returned
    }
    [[nodiscard]] bool currentReview() const noexcept {
        return review_ && stage_ && stage_->lane->reviewPlay()==review_;
    }
    void playClick() {
        if(!active_ || leaving_ || isolated_ || !stage_) return;
        if(review_) {
            const auto requested=std::exchange(review_,std::nullopt);
            if(Clock::now()<expires_ && stage_->lane->play(*requested,win_monitor_lab::bed::PlayConsent::explicitPlay))
                stopped_=false;
        } else {
            review_=stage_->lane->reviewPlay();
            expires_=Clock::now()+std::chrono::seconds(10);
            stopped_=false;
        }
        sync();
    }
    void stopBacking() {
        review_.reset();
        if(active_ && stage_) {
            stage_->lane->stop();
            stopped_=true;
        }
        sync();
    }
    void sync() {
        const auto s=stage_?stage_->lane->status():win_monitor_lab::bed::Status{};
        const bool selectable=editable();
        choose_.setEnabled(selectable); clear_.setEnabled(selectable && picked());
        prepare_.setEnabled(selectable && picked() && formatChecked_ && !stage_);
        play_.setEnabled(active_ && !leaving_ && !isolated_ && stage_ && s.state==BedState::ready);
        stop_.setEnabled(active_ && !leaving_ && !isolated_ && stage_ &&
            (review_.has_value() || s.state==BedState::playing));
        play_.setButtonText(review_?t("确认播放"):t("审阅播放"));

        juce::String status;
        if(isolated_) status=t("关闭未确认；保留缓存，禁止重开");
        else if(preparing_) status=t("正在准备，不播放");
        else if(active_ && stage_) {
            if(s.state==BedState::closing || s.state==BedState::quarantined)
                status=t("已撤销，等待设备关闭");
            else if(review_) status=t("待确认，仅发送到当前耳机");
            else if(stopped_) status=t("伴奏停止请求已提交；耳返独立");
            else switch(s.state) {
            case BedState::ready:
                status=s.frame?t("到达末尾，重新播放需确认"):t("已可用，等待明确播放");
                break;
            case BedState::playing:
                status=s.frame?t("已提交 ")+juce::String(static_cast<juce::int64>(s.frame))+t(" 帧"):
                               t("已接受播放请求，待设备提交");
                break;
            default: status=t("等待当前耳返的时钟验证"); break;
            }
        } else if(failed_) status=t("准备失败；请选有效本地 WAV 或重新查格式");
        else if(stage_) status=t("已准备，未播放");
        else if(picked()) status=t("已选，待准备");
        else status=t("未选文件");
        const auto line=t("伴奏  ·  ")+(name_.isEmpty()?juce::String{}:name_+t("  ·  "))+status;
        note_.setText(line,juce::dontSendNotification);
        note_.setTooltip(line);
    }

    juce::Label note_;
    juce::TextButton choose_,prepare_,clear_,play_,stop_;
    std::unique_ptr<juce::FileChooser> chooser_;
    std::filesystem::path selected_;
    juce::String name_;
    std::shared_ptr<const Offer> stage_;
    std::optional<win_monitor_lab::bed::Review> review_;
    Clock::time_point expires_{};
    std::uint64_t chooserEpoch_{};
    bool idle_{},formatChecked_{},preparing_{},active_{},leaving_{},isolated_{},failed_{},stopped_{};
};
} // namespace desktop
#endif
