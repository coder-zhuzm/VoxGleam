#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "core/recording/windows_mic_consent_candidate.hpp"
#include <functional>

namespace desktop {
namespace consent=voxgleam::recording::windows_mic_consent;
struct ConsentIdentity { consent::Id process{},user{},window{}; };
struct ConsentHostPorts {
    std::function<ConsentIdentity(void*)> identity;
    std::function<std::unique_ptr<consent::Port>(void*)> port;
};
#if defined(_WIN32) && defined(VOXGLEAM_WIN_MIC_CONSENT_HOST)
ConsentHostPorts nativeConsentHostPorts();
#endif

// Private diagnostic. This is not a PermissionSource and knows no audio client.
class WinMicConsentCheck final : public juce::Component, private juce::Timer {
    using Context=consent::Context;
    using Id=consent::Id;
    using Phase=consent::Phase;
    static juce::String tr(const char* s) {return juce::String::fromUTF8(s);}
    struct Owner {
        consent::Ledger ledger;
        Id epoch{1},catalog{},row{},visit{};
        bool visible{},stopped{},inCall{};
        void* peer{};
        std::optional<Context> bound;
        std::optional<consent::Gesture> gesture;
        void invalidate() noexcept {
            gesture.reset();bound.reset();ledger.leave();
            if (epoch==std::numeric_limits<Id>::max()) {stopped=true;ledger.shutdown();}
            else ++epoch;
        }
        bool available() const noexcept {return !stopped && visible && peer && catalog && row;}
        static Context make(ConsentIdentity i,Id view,Id cat,Id selected) noexcept {
            // policy is this diagnostic view epoch, not a Windows policy receipt.
            return {i.process,i.user,i.window,view,cat,selected,view};
        }
    };

    // Only the matching pointer down/up path arms AND consumes a short-lived
    // request. JUCE triggerClick, onClick, focus, keyboard auto-repeat and
    // lifecycle callbacks cannot issue a Windows request in this private tool.
    class DirectButton final : public juce::TextButton {
    public:
        std::function<void()> press,release,abandon;
        void mouseDown(const juce::MouseEvent& e) override {
            const bool okay=isShowing() && isEnabled() && e.originalComponent==this &&
                e.mods.isLeftButtonDown() && !e.mods.isRightButtonDown() && contains(e.getPosition());
            down_=okay;
            const auto fn=okay?press:abandon;
            juce::Component::SafePointer<DirectButton> safe(this);
            if (fn) fn();
            if (safe) juce::TextButton::mouseDown(e);
        }
        void mouseUp(const juce::MouseEvent& e) override {
            const bool okay=std::exchange(down_,false) && isShowing() && isEnabled() &&
                e.originalComponent==this && contains(e.getPosition()) && !e.mouseWasDraggedSinceMouseDown();
            const auto fn=okay?release:abandon;
            juce::Component::SafePointer<DirectButton> safe(this);
            juce::TextButton::mouseUp(e); // generic clicked route intentionally unbound
            if (safe && fn) fn();
        }
    private:
        bool down_{};
    };
public:
    explicit WinMicConsentCheck(ConsentHostPorts ports):ports_(std::move(ports)) {
        request_.setComponentID("winConsent.request");
        request_.setButtonText(tr("向 Windows 请求麦克风权限"));
        request_.setTooltip(tr("仅测试本应用权限，不会打开麦克风或开始录音"));
        request_.press=[this]{arm();};
        request_.release=[this]{submit();};
        request_.abandon=[this]{owner_->gesture.reset();};
        addAndMakeVisible(request_);
        label_.setComponentID("winConsent.result");
        addAndMakeVisible(label_);
        render(false,false);
        startTimer(200);
    }
    ~WinMicConsentCheck() override {
        stopTimer();
        owner_->stopped=true;owner_->invalidate();owner_->ledger.shutdown();
    }
#ifdef VOXGLEAM_WIN_EXACT_CONSENT_ROW
    struct ViewRow { Id catalog{},row{},visit{}; };
    // This profile has no generic inventory fallback, even without the reader.
    std::function<ViewRow()> exactRow;
#endif
    void updateScope(bool visible,Id catalog,Id row) {
        Id visit{};
#ifdef VOXGLEAM_WIN_EXACT_CONSENT_ROW
        const auto selected=visible && exactRow?exactRow():ViewRow{};
        catalog=selected.catalog;row=selected.row;visit=selected.visit;
#endif
        auto* p=getPeer();void* window=p?p->getNativeHandle():nullptr;
        auto hold=owner_;
        if (hold->visible==visible && hold->catalog==catalog && hold->row==row && hold->visit==visit && hold->peer==window) return;
        // Publish the replacement scope before invalidating. Unsubscribing a
        // prior WinRT object may reenter this STA and change/destroy the page.
        juce::Component::SafePointer<WinMicConsentCheck> safe(this);
        hold->visible=visible;hold->catalog=catalog;hold->row=row;hold->visit=visit;hold->peer=window;
        hold->invalidate();
        if (safe) safe->render(false,false);
    }
    void resized() override {
        auto r=getLocalBounds();request_.setBounds(r.removeFromTop(28).removeFromLeft(230));label_.setBounds(r);
    }
private:
    bool syncCurrentView() {
#ifdef VOXGLEAM_WIN_EXACT_CONSENT_ROW
        juce::Component::SafePointer<WinMicConsentCheck> safe(this);
        updateScope(isShowing(),0,0);
        return safe!=nullptr;
#else
        return true;
#endif
    }
    void invalidateAndRender(const std::shared_ptr<Owner>& hold) {
        juce::Component::SafePointer<WinMicConsentCheck> safe(this);
        hold->invalidate();
        if (safe) safe->render(false,true);
    }
    void arm() {
        if (!syncCurrentView()) return;
        auto hold=owner_;
        if (!hold->available() || hold->inCall || !ports_.identity) return;
        const auto identity=ports_.identity(hold->peer);
        auto ctx=Owner::make(identity,hold->epoch,hold->catalog,hold->row);
        if (!ctx.complete()) { invalidateAndRender(hold);return; }
        hold->ledger.enter(ctx);
        hold->bound=ctx;
        try { hold->gesture=hold->ledger.explicitPress(ctx,true); }
        catch (...) { hold->invalidate(); }
    }
    void submit() {
        if (!syncCurrentView()) return;
        auto hold=owner_;
        if (hold->inCall || !hold->gesture || !hold->bound || !hold->available()) return;
        const auto click=std::move(*hold->gesture);hold->gesture.reset();
        const auto ctx=*hold->bound;
        auto identity=ports_.identity;
        auto factory=ports_.port;
        if (Owner::make(identity(hold->peer),hold->epoch,hold->catalog,hold->row)!=ctx) {
            invalidateAndRender(hold);return;
        }
        // Native WinRT calls can pump STA messages, including closing our page.
        // Retain only the independent ledger while on the native call stack.
        juce::Component::SafePointer<WinMicConsentCheck> safe(this);
        hold->inCall=true;
        try {(void)hold->ledger.submit(click,ctx,factory(hold->peer));} catch (...) {hold->ledger.cancel();}
        hold->inCall=false;
        if (safe && safe->syncCurrentView()) safe->render(false,hold->available() && hold->bound==ctx);
    }
    void timerCallback() override {
        if (!syncCurrentView()) return;
        auto hold=owner_;
        if (hold->inCall || hold->stopped) return;
        juce::Component::SafePointer<WinMicConsentCheck> safe(this);
        hold->inCall=true;hold->ledger.tick();
        bool allowed=false;
        if (safe && safe->syncCurrentView() && hold->available() && hold->bound && hold->ledger.phase()==Phase::eligibleForRead) {
            auto ctx=*hold->bound;
            auto* p=safe->getPeer();
            const auto identity=safe->ports_.identity(hold->peer);
            if (p && p->getNativeHandle()==hold->peer &&
                Owner::make(identity,hold->epoch,hold->catalog,hold->row)==ctx)
                allowed=hold->ledger.observedAllowedNow(ctx);
            else hold->invalidate();
        }
        hold->inCall=false;
        if (safe && safe->syncCurrentView()) safe->render(allowed && hold->bound.has_value(),hold->bound.has_value()&&!hold->gesture);
    }
    void render(bool allowed,bool attempted) {
        auto& h=*owner_;
        const auto phase=h.ledger.phase();
        const bool pending=phase==Phase::waiting || phase==Phase::retiring;
        request_.setEnabled(h.available() && !pending && !h.inCall);
#ifdef VOXGLEAM_WIN_EXACT_CONSENT_ROW
        const auto empty=tr("请刷新「录音输入预览」并选择麦克风。此操作不录音。");
#else
        const auto empty=tr("请在本页选择输入。此操作不录音。");
#endif
        label_.setText(!h.available()?empty:
            phase==Phase::waiting?tr("等待 Windows 返回；未开启录音"):
            phase==Phase::retiring?tr("等待上次系统请求结束；不会重试"):
            allowed?tr("本次复查允许；不代表设备可用，未开启录音"):
            attempted?tr("尚未确认允许；未开启录音"):tr("仅检查此应用的系统许可；未连接设备"),juce::dontSendNotification);
    }
    std::shared_ptr<Owner> owner_=std::make_shared<Owner>();
    ConsentHostPorts ports_;
    DirectButton request_;
    juce::Label label_;
};
}
