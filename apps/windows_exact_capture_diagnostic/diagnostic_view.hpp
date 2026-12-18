#pragma once
#include "core/recording/windows_capture_exact_diagnostic.hpp"
#include <juce_gui_basics/juce_gui_basics.h>
#include <array>
#include <climits>
#include <functional>

namespace voxgleam_capture_diagnostic_app {
namespace ju=juce;
namespace diag=voxgleam::recording::windows_capture_exact_diagnostic;
namespace inv=diag::inventory;
using diag::consent::Id;
static inline ju::String tr(const char* s) {return ju::String::fromUTF8(s);}

// The view sees only redacted rows and lifecycle state. None of these
// return a device path, a client, a native permission, or a future permit.
class Actions {
public:
    virtual ~Actions()=default;
    virtual bool available() const noexcept=0;
    virtual bool foreground(void*) const noexcept=0;
    virtual bool refresh() noexcept=0;
    virtual inv::Phase phase() const noexcept=0;
    virtual std::vector<inv::Row> rows() const=0;
    virtual bool select(const inv::Row&,void*,Id visit,Id catalog,Id slot) noexcept=0;
    virtual void leave(bool dropWatch) noexcept=0;
    virtual bool requestApp(void*) noexcept=0;
    virtual bool testSelected() noexcept=0;
    virtual bool pending() const noexcept=0;
    virtual bool canTest() const noexcept=0;
    virtual std::optional<diag::Result> poll() noexcept=0;
};

// Single owner-thread diagnostic only. Wheel, menus, programmatic
// triggerClick/shortcuts and focus are deliberately not action gestures.
class Screen final : public ju::Component,private ju::Timer {
    class Press final : public ju::TextButton {
    public:
        std::function<Id()> stamp;
        std::function<void()> act;
        void mouseDown(const ju::MouseEvent& event) override {
            held_=eligible(event) && (event.mods.isLeftButtonDown() && !event.mods.isRightButtonDown() && !event.mods.isMiddleButtonDown()) && stamp?stamp():0;
            ju::TextButton::mouseDown(event);
        }
        void mouseUp(const ju::MouseEvent& event) override {
            const auto armed=std::exchange(held_,0);
            const auto direct=eligible(event) && !event.mouseWasDraggedSinceMouseDown();
            auto safe=SafePointer<Press>(this);
            ju::TextButton::mouseUp(event);
            if(safe && direct && armed && stamp && stamp()==armed) {
                const auto run=act;
                if(run) run();
            }
        }
    private:
        bool eligible(const ju::MouseEvent& e) const noexcept {
            return isShowing() && isEnabled() && e.originalComponent==this && contains(e.getPosition());
        }
        Id held_{};
    };
    enum Step { scan,pick,clear,request,test,count };
public:
    explicit Screen(std::unique_ptr<Actions> actions,bool simulated=false)
        : actions_(std::move(actions)) {
        banner_.setText(tr(simulated?
          "工程测试 · 合成设备和权限 · 系统未被调用":
          "本机工程诊断 · 不录音，不打开音频流，不生成 WAV"),ju::dontSendNotification);
        banner_.setColour(ju::Label::textColourId,ju::Colours::orange);
        warning_.setText(tr("权限及接口测试均可能出现 Windows 系统弹窗。应用权限不是设备权限；接口返回不证明能录音。"),ju::dontSendNotification);
        warning_.setMinimumHorizontalScale(.8f);
        chooser_.setTextWhenNothingSelected(tr("没有默认输入；请选择当前一项"));
        chooser_.setComponentID("captureDiag.rows");
        warning_.setComponentID("captureDiag.warning");
        status_.setComponentID("captureDiag.status");
        addAndMakeVisible(banner_);addAndMakeVisible(warning_);
        addAndMakeVisible(chooser_);addAndMakeVisible(status_);
        constexpr std::array names{"刷新输入","确认当前项","清除选择","请求应用麦克风权限","测试已选接口"};
        constexpr std::array ids{"scan","pick","clear","request","test"};
        for(unsigned i=0;i<count;++i) {
            auto& b=buttons_[i];
            b.setComponentID("captureDiag."+ju::String(ids[i]));
            b.setButtonText(tr(names[i]));
            b.stamp=[this]{return actionStamp();};
            b.act=[this,i]{dispatch(static_cast<Step>(i));};
            addAndMakeVisible(b);
        }
        chooser_.onChange=[this]{updateControls();};
        status(tr("请手动刷新输入。不会自动扫描或请求权限。"));
        updateControls();
        startTimer(80);
    }
    ~Screen() override {
        stopTimer();
        // In the real shell quit is allowed only after normal retirement.
        if(actions_) actions_->leave(true);
    }
    std::function<void()> readyToClose;
    void beginClose() {
        if(closing_) return;
        closing_=true;
        invalidate(true);
        status(tr("正在等待 Windows 操作退场；不会重发或撤回系统弹窗。"));
        updateControls();
    }
    void focusChanged() {
        loseForeground();
        if(!inCall_) updateControls();
    }
    void visibilityChanged() override {focusChanged();}
    void resized() override {
        auto r=getLocalBounds().reduced(10,8);
        banner_.setBounds(r.removeFromTop(31));
        warning_.setBounds(r.removeFromTop(30));
        auto picker=r.removeFromTop(40).reduced(0,4);
        buttons_[scan].setBounds(picker.removeFromLeft(100).reduced(2,0));
        buttons_[clear].setBounds(picker.removeFromRight(92).reduced(2,0));
        buttons_[pick].setBounds(picker.removeFromRight(100).reduced(2,0));
        chooser_.setBounds(picker.reduced(3,0));
        auto controls=r.removeFromTop(42).reduced(0,4);
        buttons_[request].setBounds(controls.removeFromLeft(192).reduced(2,0));
        buttons_[test].setBounds(controls.removeFromLeft(135).reduced(2,0));
        status_.setBounds(r);
    }
private:
    struct Enter {
        explicit Enter(bool& in) noexcept:f(in){f=true;}
        ~Enter(){f=false;}
        bool& f;
    };
    [[nodiscard]] void* hwnd() const noexcept {
        const auto* peer=getPeer();
        return peer?peer->getNativeHandle():nullptr;
    }
    [[nodiscard]] bool foreground() const noexcept {
        return isShowing() && actions_ && actions_->available() && actions_->foreground(hwnd());
    }
    void loseForeground() {
        if(actions_ && activeView() && !foreground()) {
            invalidate(true);
            if(!closing_) status(tr("窗口已离开前台，旧选择和结果已失效。回到窗口后请手动刷新。"));
        }
    }
    [[nodiscard]] bool activeView() const noexcept {return watching_ || selection_ || asking_ || trying_;}
    [[nodiscard]] Id actionStamp() const noexcept {return !closing_ && foreground()?uiEpoch_:0;}
    Id bump() noexcept {
        if(uiEpoch_==std::numeric_limits<Id>::max()) uiEpoch_=0;
        else if(uiEpoch_) ++uiEpoch_;
        return uiEpoch_;
    }
    void status(const ju::String& text) {
        status_.setText(text,ju::dontSendNotification);
        status_.setTooltip(text);
    }
    void invalidate(bool dropWatch) {
        bump();selection_=0;asking_=trying_=expired_=false;
        if(dropWatch) {
            watching_=listed_=false;
            rows_.clear();chooser_.clear(ju::dontSendNotification);
        } else {
            chooser_.setSelectedId(0,ju::dontSendNotification);
        }
        actions_->leave(dropWatch);
    }
    const inv::Row* candidate() const noexcept {
        const auto n=chooser_.getSelectedId();
        return n>0 && static_cast<std::size_t>(n)<=rows_.size()?&rows_[static_cast<std::size_t>(n-1)]:nullptr;
    }
    [[nodiscard]] bool correctSelection() const noexcept {
        return selection_>0 && selection_==chooser_.getSelectedId();
    }
    void updateControls() {
        const bool here=actionStamp() && !inCall_;
        const bool busy=actions_ && actions_->pending();
        const bool free=here && !busy;
        const bool exact=free && correctSelection();
        chooser_.setEnabled(free && !selection_ && listed_ && !rows_.empty());
        buttons_[scan].setEnabled(free);
        buttons_[pick].setEnabled(free && !selection_ && listed_ && candidate());
        buttons_[clear].setEnabled(here && selection_);
        buttons_[request].setEnabled(exact);
        buttons_[test].setEnabled(exact && actions_->canTest());
    }
    void dispatch(Step step) {
        if(!actionStamp() || inCall_ || !buttons_[step].isEnabled()) return;
        {
            const Enter hold(inCall_);
            try {
                if(step==scan) {
                    invalidate(true);
                    scanEpoch_=uiEpoch_;
                    watching_=scanEpoch_ && actionStamp()==scanEpoch_ && actions_->refresh();
                    if(!foreground() || closing_) invalidate(true);
                    else status(tr(watching_?"正在读取当前输入目录…":"Windows 输入目录不可用。"));
                } else if(step==clear) {
                    invalidate(false);
                    status(tr("已清除选择；请重新确认当前输入。"));
                } else if(step==pick) {
                    const auto* row=candidate();
                    const auto epoch=bump();
                    const auto menu=chooser_.getSelectedId();
                    if(row && epoch) {
                        const auto exact=*row; // do not borrow across a reentrant call
                        if(actions_->select(exact,hwnd(),epoch,scanEpoch_,static_cast<Id>(menu)) &&
                           actionStamp()==epoch && menu==chooser_.getSelectedId()) {
                            selection_=menu;
                            status(tr("已选当前输入；下一步只能显式请求应用权限。"));
                        } else if(actionStamp()==epoch) {
                            invalidate(false);
                            status(tr("输入已失效，请重新确认。"));
                        } else actions_->leave(true);
                    }
                } else {
                    if(!correctSelection()) return;
                    const auto epoch=uiEpoch_;
                    const auto began=step==request?actions_->requestApp(hwnd()):actions_->testSelected();
                    if(actionStamp()==epoch && correctSelection()) {
                        if(step==request) {
                            asking_=began;
                            status(tr(began?"已提交应用权限检查；可能由 Windows 显示弹窗。":"未提交权限请求；请复核窗口与选择。"));
                        } else {
                            trying_=began;
                            status(tr(began?"已提交精确接口诊断；不读取音频。":"未提交接口诊断；应用权限或当前选择未通过复查。"));
                        }
                    }
                }
            } catch(...) {
                invalidate(true);
                status(tr("诊断视图不可用；没有重试。"));
            }
        }
        updateControls();
    }
    void timerCallback() override {
        if(inCall_ || !actions_) return;
        {
            const Enter hold(inCall_);
            loseForeground();
            if(watching_) {
                const auto epoch=scanEpoch_;
                const auto phase=actions_->phase();
                if(watching_ && epoch==scanEpoch_) {
                    if(phase==inv::Phase::revoked) {
                        invalidate(true);
                        status(tr("输入目录已撤销。请手动刷新，不会自动重试。"));
                    } else if(phase==inv::Phase::ready && !listed_) {
                        try {
                            auto view=actions_->rows();
                            if(watching_ && epoch==scanEpoch_ && foreground() && !closing_) {
                                rows_=std::move(view);
                                listed_=true;
                                for(unsigned i=0;i<rows_.size() && i<static_cast<unsigned>(INT_MAX);++i) {
                                    const std::wstring label(rows_[i].display());
                                    const auto safe=ju::String(label.c_str());
                                    chooser_.addItem(ju::String(i+1)+"  "+safe,static_cast<int>(i+1));
                                }
                                status(tr(rows_.empty()?"没有可选输入。":"请选择并确认一项；不会默认选择。"));
                            }
                        } catch(...) {invalidate(true);status(tr("输入目录不可用。"));}
                    }
                }
            }
            const auto exact=uiEpoch_;
            const auto result=actions_->poll(); // retire even when hidden, never starts anything
            if(!closing_ && exact==uiEpoch_ && foreground() && correctSelection()) {
                if(result) {
                    trying_=false;
                    if(*result==diag::Result::requestedInterfaceReturnedAndReleased)
                        status(tr("所选接口请求返回了音频客户端，引用已释放。未验证设备或录音。"));
                    else if(*result==diag::Result::expired) {
                        expired_=true;
                        status(tr("接口诊断未及时确认；仍等待 Windows 退场。"));
                    }
                    else status(tr("接口诊断未确认成功。不会自动重试。"));
                }
                if(!actions_->pending() && asking_) {
                    asking_=false;
                    status(tr(actions_->canTest()?
                       "有可复查的应用权限回执；测试时还会重新检查。":
                       "应用权限未核对通过。未开启麦克风。"));
                } else if(!actions_->pending() && expired_) {
                    expired_=false;
                    status(tr("等待已结束；接口结果未确认。"));
                } else if(!actions_->pending() && trying_) {
                    trying_=false;
                    status(tr("接口结果未确认。未开启录音。"));
                }
            }
        }
        updateControls();
        if(closing_ && !actions_->pending() && readyToClose) {
            auto finish=std::exchange(readyToClose,{});
            finish(); // possibly destroys this view; no more use
        }
    }
    std::unique_ptr<Actions> actions_;
    std::array<Press,count> buttons_;
    ju::ComboBox chooser_;
    ju::Label banner_,warning_,status_;
    std::vector<inv::Row> rows_;
    Id uiEpoch_{1},scanEpoch_{};
    int selection_{};
    bool watching_{},listed_{},asking_{},trying_{},expired_{},closing_{},inCall_{};
};
}
