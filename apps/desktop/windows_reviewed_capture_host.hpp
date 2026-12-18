#pragma once

#include "core/recording/windows_capture_bridge.hpp"
#include <juce_gui_basics/juce_gui_basics.h>
#include <algorithm>
#include <climits>

namespace desktop::windows_reviewed_capture {
namespace cap=voxgleam::recording::windows_capture;
namespace cw=cap::ui;
namespace fs=std::filesystem;
namespace gui=juce;
using cap::Id;

// No installed workspace, native provider, default directory, or permission
// implementation is supplied here. The owner must keep this host alive until
// mayRelease(), and supply real exclusive ownership and an explicit chooser.
class Host final : public gui::Component, private gui::Timer {
    enum Step : unsigned { scan, pickInput, authorize, review, pickChannel, folder, start, stop, cancel, count };
    struct Gesture {
        Id view{};
        int row{},channel{};
        friend bool operator==(Gesture,Gesture)=default;
    };
    class Button final : public gui::TextButton {
    public:
        std::function<void(Gesture)> send;
        Gesture offered{};
        void mouseDown(const gui::MouseEvent& e) override {
            held_=eligible() && e.mods.isLeftButtonDown()?offered:Gesture{};
            gui::TextButton::mouseDown(e);
        }
        void mouseUp(const gui::MouseEvent& e) override {
            const auto safe=gui::Component::SafePointer<Button>(this);
            gui::TextButton::mouseUp(e);
            if(safe) safe->held_={};
        }
        bool keyPressed(const gui::KeyPress& key) override {
            if(!key.isKeyCode(gui::KeyPress::returnKey) && !key.isKeyCode(gui::KeyPress::spaceKey)) return false;
            if(eligible() && !key_.view) {key_=offered; keyCode_=key.getKeyCode();}
            return true;
        }
        bool keyStateChanged(bool down) override {
            if(!down && key_.view && !gui::KeyPress::isKeyCurrentlyDown(keyCode_)) {
                fire(std::exchange(key_,{}));
                return true;
            }
            return false;
        }
        void focusLost(FocusChangeType why) override {
            key_={};
            gui::TextButton::focusLost(why);
        }
    private:
        bool eligible() const noexcept {return isEnabled() && isShowing();}
        void clicked() override {fire(std::exchange(held_,{}));}
        void fire(Gesture intent) {
            const auto fn=send;
            if(eligible() && intent.view && intent==offered && fn) fn(intent);
        }
        Gesture held_{},key_{};
        int keyCode_{};
    };
public:
    struct Folder {fs::path parent; bool explicitlyChosen{}, verifiedLocal{};};
    struct Services {
        using Complete=std::function<void(Folder)>;
        std::function<void(Complete)> showFolder; // return on the JUCE message thread
        std::function<cap::Bridge::Lease()> acquireExclusive;
    };
    Host(std::shared_ptr<cap::Bridge> bridge,Services services={},bool enabled=false)
        : bridge_(std::move(bridge)),services_(std::move(services)),enabled_(enabled) {
        constexpr std::array captions{"刷新输入","确认输入","请求权限","检查格式","确认通道","选择保存目录","开始录音","停止并保存","取消"};
        constexpr std::array ids{"refresh","pick","authorize","review","channel-confirm","folder","start","stop","cancel"};
        for(unsigned i=0;i<count;++i) {
            auto& button=buttons_[i];
            button.setButtonText(t(captions[i]));
            button.setComponentID("winReviewedCapture."+gui::String(ids[i]));
            button.send=[this,i](Gesture g){dispatch(static_cast<Step>(i),g);};
            addAndMakeVisible(button);
        }
        devices_.setComponentID("winReviewedCapture.devices");
        channel_.setComponentID("winReviewedCapture.channel");
        state_.setComponentID("winReviewedCapture.state");
        devices_.setTextWhenNothingSelected(t("请选择麦克风"));
        devices_.setTitle(t("准确输入设备"));
        channel_.setTextWhenNothingSelected(t("请选择录制通道"));
        channel_.setTitle(t("录制通道"));
        devices_.onChange=[this]{update();};
        channel_.onChange=[this]{update();};
        addAndMakeVisible(devices_);
        addAndMakeVisible(channel_);
        addAndMakeVisible(state_);
        state_.setMinimumHorizontalScale(.8f);
        update();
    }
    ~Host() override {stopTimer(); unmount();}

    [[nodiscard]] bool mount() {
        if(!uiThread() || !enabled_ || !bridge_ || !isShowing() || mounted_ || !bridge_->mayLeave()) return false;
        bridge_->appear();
        if(bridge_->view().next==cw::Need::hidden) return false;
        mounted_=true;
        startTimerHz(20);
        update();
        return true;
    }
    void unmount() noexcept {
        if(!mounted_) return;
        mounted_=false;
        pending_={}; // late picker never carries across a visit
        approvedFolder_.reset();
        try { bridge_->leave(); update(); } catch(...) {}
    }
    [[nodiscard]] bool mayRelease() const noexcept {return !mounted_ && (!bridge_ || bridge_->mayLeave());}

    void resized() override {
        auto r=getLocalBounds().reduced(10,8);
        const auto row=[&]{return r.removeFromTop(38).reduced(0,3);};
        auto a=row();
        buttons_[scan].setBounds(a.removeFromLeft(105).reduced(2,0));
        buttons_[pickInput].setBounds(a.removeFromRight(100).reduced(2,0)); devices_.setBounds(a.reduced(2,0));
        a=row();
        buttons_[authorize].setBounds(a.removeFromLeft(105).reduced(2,0));
        buttons_[review].setBounds(a.removeFromLeft(100).reduced(2,0));
        buttons_[pickChannel].setBounds(a.removeFromRight(100).reduced(2,0)); channel_.setBounds(a.reduced(2,0));
        a=row();
        buttons_[folder].setBounds(a.removeFromLeft(125).reduced(2,0));
        buttons_[start].setBounds(a.removeFromLeft(110).reduced(2,0));
        buttons_[stop].setBounds(a.removeFromLeft(110).reduced(2,0));
        buttons_[cancel].setBounds(a.removeFromLeft(100).reduced(2,0));
        state_.setBounds(row());
    }

private:
    static gui::String t(const char* text) {return gui::String::fromUTF8(text);}
    static bool uiThread() noexcept {
        const auto* mm=gui::MessageManager::getInstanceWithoutCreating();
        return mm && mm->isThisTheMessageThread();
    }
    struct Picker {Id ticket{},view{};};
    struct ChosenFolder {fs::path parent; cw::raw::Choice scope;};
    struct MenuRow {int id{};cap::InputRow row;};
    struct Snapshot {
        cw::View view;
        std::optional<cap::InputRow> selected;
        std::optional<cap::ho::ReviewFormat> format;
        std::array<bool,count> can{};
    };
    void timerCallback() override {
        if(mounted_ && !isShowing()) unmount();
        if(bridge_ && (mounted_ || !bridge_->mayLeave())) bridge_->tick();
        update();
        if(mayRelease()) stopTimer();
    }
    [[nodiscard]] const MenuRow* selectedMenu() const noexcept {
        const auto id=devices_.getSelectedId();
        const auto it=std::find_if(rows_.begin(),rows_.end(),[&](const auto& row){return row.id==id;});
        return it!=rows_.end()?&*it:nullptr;
    }
    [[nodiscard]] Snapshot state() const {
        Snapshot s;
        if(!mounted_ || !isShowing()) return s;
        s.view=bridge_->view();
        s.selected=bridge_->selectedUnformattedRow();
        s.format=bridge_->verifiedFormat();
        const auto refresh=bridge_->refreshState();
        const bool choosing=pending_.ticket!=0;
        const auto* row=selectedMenu();
        const auto channel=channel_.getSelectedId();
        const auto& input=s.view.input;
        const bool pickedExact=row && s.selected && row->row.catalog==s.selected->catalog && row->row.object==s.selected->object;
        const bool candidate=pickedExact && s.format && channel>0 && static_cast<unsigned>(channel)<=s.format->channels;
        const bool confirmed=candidate && input.input==s.selected->object && input.catalog==s.selected->catalog &&
             input.channels==s.format->channels && input.rate==s.format->rate && input.monoChannel==static_cast<unsigned>(channel-1);
        const bool idle=refresh==cap::RefreshState::idle && !choosing;
        const bool free=idle && bridge_->mayLeave();
        auto& can=s.can;
        can[scan]=free;
        can[pickInput]=free && row && !pickedExact;
        can[authorize]=free && pickedExact && s.view.permission==cw::PermissionAction::askSystem;
        can[review]=idle && pickedExact && bridge_->mayReview();
        can[pickChannel]=idle && candidate && !confirmed;
        can[folder]=idle && confirmed && s.view.mayChooseFolder && bool(services_.showFolder);
        can[start]=idle && confirmed && s.view.mayStart && approvedFolder_ &&
            approvedFolder_->scope==input && approvedFolder_->parent==s.view.folder && bool(services_.acquireExclusive);
        can[stop]=idle && s.view.mayStop;
        can[cancel]=choosing || refresh==cap::RefreshState::reading || !bridge_->mayLeave();
        return s;
    }
    [[nodiscard]] Gesture gesture(const Snapshot& s) const noexcept {
        return {s.view.version,devices_.getSelectedId(),channel_.getSelectedId()};
    }
    void menu() {
        const auto next=mounted_?bridge_->inputRows():std::vector<cap::InputRow>{};
        const auto same=[](const MenuRow& a,const cap::InputRow& b) {
            return a.row.catalog==b.catalog && a.row.object==b.object && a.row.name==b.name;
        };
        if(std::ranges::equal(rows_,next,same)) return;
        rows_.clear();
        devices_.clear(gui::dontSendNotification);
        for(const auto& input:next) {
            if(menuId_==INT_MAX) break; // fail closed, never reuse a menu identity
            auto label=t(input.name.c_str()).removeCharacters("\r\n\t").trim().substring(0,84);
            if(label.isEmpty()) label=t("未命名麦克风");
            rows_.push_back({++menuId_,input});
            devices_.addItem(label,menuId_);
        }
        devices_.setSelectedId(0,gui::dontSendNotification);
    }
    void update() {
        menu();
        const auto format=mounted_?bridge_->verifiedFormat():std::nullopt;
        if(approvedFolder_ && (!format || approvedFolder_->scope!=bridge_->view().input)) approvedFolder_.reset();
        if(format!=shownFormat_) {
            shownFormat_=format;
            channel_.clear(gui::dontSendNotification);
            if(format) for(unsigned i=1;i<=format->channels;++i)
                channel_.addItem(t("通道 ")+gui::String(i),static_cast<int>(i));
        }
        const auto s=state();
        const auto g=gesture(s);
        devices_.setEnabled(s.can[scan] && !rows_.empty());
        channel_.setEnabled(s.format.has_value() && !pending_.ticket && s.view.next!=cw::Need::busy);
        for(unsigned i=0;i<count;++i) {
            buttons_[i].offered=g;
            buttons_[i].setEnabled(s.can[i]);
        }
        auto copy=t(enabled_?"刷新后选择麦克风。只有单独点击开始才录音。":"Windows 录音候选未启用。");
        if(mounted_) {
            if(s.view.stage==cw::Stage::saved && !s.view.publishedRaw.empty()) copy=t("已保存原始干声：raw.wav");
            else if(s.view.stage==cw::Stage::failed) copy=t("未确认本次录音已保存。");
            else if(s.view.stage==cw::Stage::recording) copy=t("正在录音 · 原始单轨");
            else if(s.view.stage==cw::Stage::stopping || s.view.stage==cw::Stage::aborting) copy=t("等待结束确认；尚未保存。");
            else if(s.view.stage==cw::Stage::opening) copy=t("正在打开已确认的输入；尚未开始。");
            else if(pending_.ticket) copy=t("请选择现有本机目录；只会在其下创建新的录音目录。");
            else if(s.format) copy=gui::String(s.format->rate)+" Hz  ·  "+gui::String(s.format->channels)+t(" 通道。请选择并确认录制通道。");
            else if(s.can[review]) copy=t("需在同一个已返回的客户端上检查格式，不开始录音。");
            else if(s.can[authorize]) copy=t("确认的输入仅划定本次操作；系统麦克风权限不是设备凭证。");
        }
        state_.setText(copy,gui::dontSendNotification);
        state_.setTooltip(copy);
    }

    void dispatch(Step step,Gesture shown) {
        if(!uiThread() || !mounted_ || !isShowing()) return;
        const auto actual=state();
        if(!shown.view || shown!=gesture(actual) || !actual.can[step]) return;
        const auto safe=gui::Component::SafePointer<Host>(this);
        try {
            switch(step) {
                case scan: (void)bridge_->requestRefresh(shown.view,true); break; // no synchronous fallback
                case pickInput: {
                    const auto row=selectedMenu()->row;
                    (void)bridge_->chooseExact(shown.view,row.catalog,row.object,true);
                    break;
                }
                case authorize: (void)bridge_->askPermission(shown.view,true); break;
                case review: (void)bridge_->reviewFormat(shown.view,true); break;
                case pickChannel:
                    if(bridge_->confirmChannel(shown.view,static_cast<unsigned>(shown.channel-1),true)) approvedFolder_.reset();
                    break;
                case folder: chooseFolder(shown.view); break;
                case start: startHere(actual,shown); break;
                case stop: (void)bridge_->stop(shown.view,true); break;
                case cancel: {
                    approvedFolder_.reset();
                    if(const auto pending=std::exchange(pending_,{});pending.ticket)
                        (void)bridge_->finishFolder(pending.ticket,{},false);
                    else if(bridge_->refreshState()==cap::RefreshState::reading)
                        (void)bridge_->cancelRefresh(shown.view,true);
                    else (void)bridge_->cancel(shown.view,true);
                    break;
                }
                default: break;
            }
        } catch(...) {if(safe) safe->unmount();}
        if(safe) safe->update();
    }
    void chooseFolder(Id seen) {
        const auto ticket=bridge_->chooseFolder(seen,true);
        if(!ticket) return;
        approvedFolder_.reset();
        pending_={ticket,bridge_->view().version};
        const auto present=services_.showFolder;
        present([safe=gui::Component::SafePointer<Host>(this),ticket](Folder folder) {
            if(!uiThread() || !safe || !safe->mounted_ || !safe->isShowing() || safe->pending_.ticket!=ticket) return;
            const auto pick=std::exchange(safe->pending_,{});
            try {
                const auto fresh=safe->bridge_->view().version==pick.view && safe->bridge_->verifiedFormat().has_value();
                if(safe->bridge_->finishFolder(ticket,folder.verifiedLocal?folder.parent:fs::path{},
                                               fresh && folder.explicitlyChosen)) {
                    const auto view=safe->bridge_->view();
                    safe->approvedFolder_=ChosenFolder{view.folder,view.input};
                }
                safe->update();
            } catch(...) {safe->unmount();}
        });
    }
    void startHere(const Snapshot& before,Gesture shown) {
        if(before.view.folder.empty() || sequence_==std::numeric_limits<Id>::max()) return;
        const auto request=++sequence_;
        const auto safe=gui::Component::SafePointer<Host>(this);
        const auto acquire=services_.acquireExclusive;
        const auto lease=acquire();
        if(!safe || !lease || !lease->current()) return;
        const auto after=safe->state();
        if(shown!=safe->gesture(after) || !after.can[start] || after.format!=before.format ||
           after.view.input!=before.view.input || after.view.folder!=before.view.folder) return;
        const auto now=std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        const auto path=after.view.folder/("Take-"+std::to_string(now)+"-"+std::to_string(request));
        (void)safe->bridge_->start(shown.view,true,path,lease); // preserves exclusive, freshness and no replacement checks
    }

    std::shared_ptr<cap::Bridge> bridge_;
    Services services_;
    const bool enabled_;
    bool mounted_{};
    Id sequence_{};
    int menuId_{};
    Picker pending_;
    std::optional<ChosenFolder> approvedFolder_;
    std::optional<cap::ho::ReviewFormat> shownFormat_;
    std::vector<MenuRow> rows_;
    std::array<Button,count> buttons_;
    gui::ComboBox devices_,channel_;
    gui::Label state_;
};
} // namespace desktop::windows_reviewed_capture
