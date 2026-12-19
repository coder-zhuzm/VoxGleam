#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "core/recording/windows_input_refresh.hpp"

namespace desktop {

// A read-only Windows capture-interface preview, NOT the WASAPI route
// picker, PermissionSource, or a recording owner. Keep native IDs inside
// the selector and never export a selected target to another component.
class WinCaptureInterfacePreview final : public juce::Component, private juce::Timer {
    using CapturePorts=voxgleam::recording::windows_capture::RefreshPorts;
public:
#ifdef VOXGLEAM_WIN_EXACT_CONSENT_ROW
    struct Selection { std::uint64_t catalog{},slot{},visit{}; };
#if defined(VOXGLEAM_WIN_DESTINATION_READ_REVIEW)
    std::function<void(Selection)> folderReviewScopeChanged;
#endif
    // Local opaque view coordinates, never an interface path or permission.
    // visit distinguishes A -> B -> A between two observations.
    [[nodiscard]] Selection currentConsentRow() const {
        if (!active_ || !isShowing() || !selected_ || selected_!=list_.getSelectedId()
            || exhausted_ || status_!=Status::listed) return {};
        return scope_;
    }
#endif
    explicit WinCaptureInterfacePreview(CapturePorts ports) : refresh_(std::move(ports)) {
        addAndMakeVisible(title_); addAndMakeVisible(list_); addAndMakeVisible(ask_);
        addAndMakeVisible(cancel_); addChildComponent(clearSelection_); addAndMakeVisible(note_);
        title_.setText(t("录音输入预览"),juce::dontSendNotification);
        title_.setFont(title_.getFont().boldened());
        list_.setComponentID("winCapturePreview.list");
        list_.setTitle(t("预览麦克风，仅查看设备"));
        list_.setTextWhenNothingSelected(t("选择麦克风以查看"));
        ask_.setComponentID("winCapturePreview.refresh");
        ask_.setButtonText(t("刷新麦克风"));
        cancel_.setComponentID("winCapturePreview.cancel");
        cancel_.setButtonText(t("取消刷新"));
        clearSelection_.setComponentID("winCapturePreview.clear");
        clearSelection_.setButtonText(t("清除选择"));
        clearSelection_.setTooltip(t("只取消当前麦克风预览，不改变 Windows 权限或设备。"));
        note_.setComponentID("winCapturePreview.status");
        note_.setMinimumHorizontalScale(.8f);
        ask_.onClick=[this]{begin();};
        cancel_.onClick=[this]{
            if (active_ && refresh_.state()==State::reading) reset(Status::cancelled);
        };
        clearSelection_.onClick=[this]{
            if (!active_ || !isShowing() || refresh_.state()!=State::idle ||
                status_!=Status::listed || !selected_ || selected_!=list_.getSelectedId()) return;
            // No new catalog or authority. A later choice (even of the same row)
            // acquires a fresh visit before it can scope an explicit permission check.
            selected_=0;
            list_.setSelectedId(0,juce::dontSendNotification);
            update();
            list_.grabKeyboardFocus();
        };
        list_.onChange=[this]{select();};
        update();
    }
    ~WinCaptureInterfacePreview() override {
        stopTimer();
        session_.invalidate(); // no worker callback retains this component
    }

    void ownerVisible(bool visible) {
        if (active_==visible) return;
        active_=visible;
        if (!visible) reset(Status::idle);
        else update(); // appearance is not a request to enumerate
    }
    void invalidateInventory() {
        if (active_) reset(Status::expired);
    }
    void resized() override {
        auto r=getLocalBounds();
        title_.setBounds(r.removeFromTop(24));
        auto row=r.removeFromTop(30);
        cancel_.setBounds(row.removeFromRight(98)); clearSelection_.setBounds(cancel_.getBounds()); row.removeFromRight(6);
        ask_.setBounds(row.removeFromRight(106)); row.removeFromRight(6);
        list_.setBounds(row);
        note_.setBounds(r.removeFromTop(27));
    }
private:
    using Status=voxgleam::recording::windows_capture_selector::Status;
    using Item=voxgleam::recording::windows_capture_selector::Item;
    using State=voxgleam::recording::windows_capture::RefreshState;
    struct MenuRow { int id{}; Item item; };
    static juce::String t(const char* s) { return juce::String::fromUTF8(s); }

    void begin() {
        if (!active_ || !isShowing() || refresh_.state()!=State::idle) return;
        clear();
        try {
            const auto ticket=session_.begin(true);
            if (ticket && refresh_.request(*ticket)) {
                status_=Status::refreshing;
                startTimerHz(20);
                update();
                return;
            }
        } catch (...) {}
        reset(Status::failed);
    }
    void timerCallback() override {
        auto work=refresh_.take();
        if (!work) return;
        stopTimer();
        if (active_ && work->ticket.active()) {
            try {
                if (!session_.accept(work->ticket,std::move(work->read))) {
                    reset(Status::failed);
                    return;
                }
                status_=session_.status();
                if (status_==Status::listed) rebuild();
            } catch (...) {reset(Status::failed);return;}
        }
        update();
    }
    void reset(Status status) {
        session_.invalidate();
        status_=status;
        clear();
        if (refresh_.state()==State::idle) stopTimer();
        update();
    }
    void clear() {
        list_.hidePopup();
        list_.clear(juce::dontSendNotification);
        rows_.clear();
        selected_=0;
    }
    void rebuild() {
        for (const auto& item:session_.items()) {
            // Do not recycle ComboBox IDs across snapshots: a queued callback
            // from an old popup cannot select a different row by position.
            if (lastMenuId_==std::numeric_limits<int>::max()) {
                reset(Status::failed);
                return;
            }
            rows_.push_back({++lastMenuId_,item});
            list_.addItem(juce::String(item.display.c_str()),lastMenuId_);
        }
    }
    void select() {
        const auto id=list_.getSelectedId();
        const auto row=std::find_if(rows_.begin(),rows_.end(),[&](const auto& x){return x.id==id;});
        if (active_ && refresh_.state()==State::idle && row!=rows_.end() &&
            session_.choose(row->item.refreshed,row->item.slot)) {
#ifdef VOXGLEAM_WIN_EXACT_CONSENT_ROW
            if (selected_!=id && !exhausted_) {
                if (scope_.visit==std::numeric_limits<std::uint64_t>::max()) exhausted_=true;
                else scope_={row->item.refreshed,static_cast<std::uint64_t>(row->item.slot),scope_.visit+1};
            }
#endif
            selected_=id; // discard the exact path immediately
        }
        list_.setSelectedId(selected_,juce::dontSendNotification);
        update();
    }
    void update() {
        const auto state=refresh_.state();
        const auto ready=active_ && state==State::idle;
        ask_.setEnabled(ready && refresh_.available());
        const bool canClear=ready && status_==Status::listed && selected_!=0;
        clearSelection_.setVisible(canClear);
        cancel_.setVisible(!canClear);
        cancel_.setEnabled(active_ && state==State::reading);
        list_.setEnabled(ready && !rows_.empty());
        auto copy=t("仅预览设备 · 不申请麦克风权限，不开始录音");
        if (state==State::reading) copy=t("正在刷新麦克风列表 · 不会开始录音");
        else if (state==State::retiring) copy=t("正在结束上一次刷新");
        else switch (status_) {
            case Status::listed:
                if (rows_.empty()) copy=t("Windows 未返回可预览的麦克风");
                else if (selected_) copy=t("仅预览了所选麦克风 · 未连接或录音");
                break;
            case Status::denied: copy=t("Windows 拒绝读取列表 · 未申请录音权限"); break;
            case Status::unsupported: copy=t("当前 Windows 环境不支持此列表"); break;
            case Status::timedOut: copy=t("读取超时 · 可手动刷新"); break;
            case Status::cancelled: copy=t("已取消刷新"); break;
            case Status::expired: copy=t("列表已失效 · 请重新刷新"); break;
            case Status::failed: copy=t("无法读取麦克风列表 · 可手动刷新"); break;
            default: break;
        }
        note_.setText(copy,juce::dontSendNotification);
        note_.setTooltip(copy);
#if defined(VOXGLEAM_WIN_DESTINATION_READ_REVIEW)
        if(folderReviewScopeChanged) folderReviewScopeChanged(currentConsentRow());
#endif
    }

    voxgleam::recording::windows_capture_selector::Session session_;
    voxgleam::recording::windows_capture::AsyncRefresh refresh_;
    juce::Label title_,note_;
    juce::ComboBox list_;
    juce::TextButton ask_,cancel_,clearSelection_;
    std::vector<MenuRow> rows_;
    Status status_{Status::idle};
    int lastMenuId_{},selected_{};
    bool active_{};
#ifdef VOXGLEAM_WIN_EXACT_CONSENT_ROW
    Selection scope_{};
    bool exhausted_{};
#endif
};
}
