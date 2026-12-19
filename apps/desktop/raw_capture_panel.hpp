#pragma once

#include "core/recording/raw_capture_workflow.hpp"
#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include <memory>
#include <utility>

namespace desktop::raw_capture_panel {
namespace capture=voxgleam::recording::capture_workflow;

enum class Action { none, authorize, settings, chooseInput, chooseFolder, start, stop, cancel, copySavedPath };
struct Display {
    capture::View state;
    juce::String inputName; // presenter's name for the exact selected source
    bool synthetic{};
};

// Message-thread-only, inert view. The host owns permission dialogs,
// reviewed endpoint identities, chooser lifetime, and all transport work.
// A request is an explicit gesture, not authorization by itself: recheck
// the exact workflow revision/selection/permission again in the owner.
class Port {
public:
    virtual ~Port()=default;
    [[nodiscard]] virtual Display snapshot() const=0;
    virtual void request(Action,capture::Id shownRevision)=0;
};

namespace detail {
struct Intent {
    Action action{};
    capture::Id revision{};
    friend bool operator==(const Intent&,const Intent&)=default;
};

class Button final : public juce::TextButton {
public:
    void present(Intent intent) noexcept {offered_=intent;}
    std::function<void(Intent)> send;

    // Pin at mouse-down and dispatch the same intent at release. A newly
    // rendered Start/Stop (or settings/permission) must not inherit a press.
    void mouseDown(const juce::MouseEvent& e) override {
        held_=eligible()?offered_:Intent{};
        juce::TextButton::mouseDown(e);
    }
    void mouseUp(const juce::MouseEvent& e) override {
        const auto self=juce::Component::SafePointer<Button>(this);
        juce::TextButton::mouseUp(e);
        if(self) self->held_={};
    }
    bool keyPressed(const juce::KeyPress& key) override {
        if(!key.isKeyCode(juce::KeyPress::returnKey) && !key.isKeyCode(juce::KeyPress::spaceKey)) return false;
        if(eligible() && !key_.revision) {
            keyCode_=key.getKeyCode();
            key_=offered_;
        }
        return true; // Wait for release; repeated key-down cannot start or stop.
    }
    bool keyStateChanged(bool keyIsDown) override {
        if(!keyIsDown && key_.revision && !juce::KeyPress::isKeyCurrentlyDown(keyCode_)) {
            fire(std::exchange(key_,{}));
            return true;
        }
        return false;
    }
    void focusLost(FocusChangeType why) override {
        key_={};
        juce::TextButton::focusLost(why);
    }
    void clearGesture() noexcept {held_={}; key_={};}

private:
    [[nodiscard]] bool eligible() const noexcept {return isEnabled() && isShowing();}
    void clicked() override {fire(std::exchange(held_,{}));}
    void fire(Intent i) {
        if(!eligible() || i.action==Action::none || !i.revision) return;
        // The host can synchronously close the panel while handling a press.
        const auto callback=send;
        if(callback) callback(i);
    }
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override {
        // Direct, guarded activation; JUCE's default triggerClick() posts an
        // unversioned message which might arrive on a different transport.
        const auto self=juce::Component::SafePointer<Button>(this);
        juce::AccessibilityActions a;
        a.addAction(juce::AccessibilityActionType::press,[self]{
            if(self) self->fire(self->offered_);
        });
        return std::make_unique<juce::AccessibilityHandler>(*this,juce::AccessibilityRole::button,std::move(a));
    }
    Intent offered_{}, held_{}, key_{};
    int keyCode_{};
};
} // namespace detail

class RawCapturePanel final : public juce::Component {
public:
    explicit RawCapturePanel(std::weak_ptr<Port> port,bool offerSavedPathCopy=false,bool vocalPair=false)
        : port_(std::move(port)),offerSavedPathCopy_(offerSavedPathCopy),vocalPair_(vocalPair) {
        setTitle(t(vocalPair_?"录制干声与湿声":"录制原始干声"));
        setFocusContainerType(FocusContainerType::keyboardFocusContainer);
        setOpaque(true);
        label(title_,getTitle(),18,paper_,true);
        label(format_,t(vocalPair_?"WAV · 24-bit · 1ch + 2ch":"WAV · 24-bit · MONO"),12,muted_);
        format_.setJustificationType(juce::Justification::centredRight);
        label(permissionLabel_,t("麦克风权限"),13,muted_);
        label(inputLabel_,t("输入设备"),13,muted_);
        label(folderLabel_,t("保存位置"),13,muted_);
        label(permission_,{},13,paper_);
        label(input_,{},13,paper_);
        label(status_,{},14,paper_,true);
        permission_.setComponentID("raw.permission-state");
        input_.setComponentID("raw.input-state");
        status_.setComponentID("raw.status");
        button(authorization_,"raw.permission",1);
        button(source_,"raw.input",2);
        button(location_,"raw.folder",3);
        field(folder_,"raw.path",t("所选保存位置"),4);
        button(transport_,"raw.record",5);
        button(cancel_,"raw.cancel",6);
        field(receipt_,"raw.saved-path",t(vocalPair_?"已保存的双轨文件夹":"已保存的原始干声路径"),7);
        if (offerSavedPathCopy_) {
            button(copyPath_,"raw.copy-saved-path",8);
            copyPath_.setTooltip(t("只复制已保存录音的本地路径，不会打开或播放录音。"));
        }
        transport_.setColour(juce::TextButton::buttonColourId,juce::Colour::fromRGB(39,92,81));
        refresh();
    }

    // The host can poll or notify through a SafePointer on its message
    // thread. This never sends commands, opens a dialog, or touches disk.
    void refresh() {
        using enum capture::Stage;
        const auto p=port_.lock();
        const auto shown=p?p->snapshot():Display{};
        const auto& v=shown.state;
        const bool active=isShowing() && p && v.version && v.next!=capture::Need::hidden;
        title_.setText(getTitle()+(shown.synthetic?t(" · 合成验收"):juce::String{}),juce::dontSendNotification);

        content(permission_,active?permissionText(v):t("未接入"));
        auto input=v.input.input?shown.inputName:t("未选择麦克风");
        if(v.input.input) {
            if(input.isEmpty()) input=t("已选麦克风");
            input+=t(" · 通道 ")+juce::String(int(v.input.monoChannel)+1);
        }
        content(input_,active?input:t("未选择麦克风"));
        const auto path=active?displayPath(v.folder):juce::String{};
        setField(folder_,path);
        const auto finalPath=active && v.stage==saved?displayPath(savedPath(v)):juce::String{};
        setField(receipt_,finalPath);
        receipt_.setVisible(finalPath.isNotEmpty());
        if (offerSavedPathCopy_) {
            copyPath_.setVisible(finalPath.isNotEmpty());
            bind(copyPath_,active,v,Action::copySavedPath,t(vocalPair_?"复制双轨目录":"复制录音路径"));
        }
        content(status_,active?statusText(v,finalPath.isNotEmpty()):t("录音未接入"));
        status_.setColour(juce::Label::textColourId,
            active && (v.stage==failed || v.stage==aborting)?danger_:v.stage==saved && active?accent_:paper_);

        const auto perm=v.permission==capture::PermissionAction::askSystem?Action::authorize:Action::settings;
        bind(authorization_,active,v,perm,permissionButton(v));
        bind(source_,active,v,Action::chooseInput,t("选麦克风"));
        bind(location_,active,v,Action::chooseFolder,t("选择位置"));
        bind(transport_,active,v,v.stage==recording?Action::stop:Action::start,
             v.stage==recording?t("停止并保存"):t(vocalPair_?"开始双轨录音":"开始录音"));
        bind(cancel_,active,v,Action::cancel,t("取消录音"));
    }

#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
    void retireRecordGesture() noexcept {transport_.clearGesture();}
#endif
    void visibilityChanged() override {
        if(!isShowing()) for(auto* b:buttons()) b->clearGesture();
        refresh();
    }
    void paint(juce::Graphics& g) override {
        g.fillAll(back_);
        g.setColour(rail_);
        for(const auto y:{43,181,236}) if(y<getHeight()) g.drawHorizontalLine(y,12.f,float(getWidth()-12));
    }
    void resized() override {
        auto area=getLocalBounds().reduced(12,0);
        auto header=area.removeFromTop(43);
        format_.setBounds(header.removeFromRight(155));
        title_.setBounds(header);
        row(area.removeFromTop(46),permissionLabel_,permission_,authorization_);
        row(area.removeFromTop(46),inputLabel_,input_,source_);
        row(area.removeFromTop(46),folderLabel_,folder_,location_);
        auto actions=area.removeFromTop(55).reduced(0,8);
        transport_.setBounds(actions.removeFromRight(110).reduced(1,1));
        cancel_.setBounds(actions.removeFromRight(102).reduced(4,1));
        status_.setBounds(actions);
        auto savedRow=area.removeFromTop(39).reduced(0,5);
        if (offerSavedPathCopy_) copyPath_.setBounds(savedRow.removeFromRight(124).withTrimmedLeft(7));
        receipt_.setBounds(savedRow);
    }

private:
    static inline const auto back_=juce::Colour::fromRGB(19,26,29);
    static inline const auto rail_=juce::Colour::fromRGB(51,67,71);
    static inline const auto paper_=juce::Colour::fromRGB(234,243,242);
    static inline const auto muted_=juce::Colour::fromRGB(166,189,191);
    static inline const auto accent_=juce::Colour::fromRGB(172,232,199);
    static inline const auto danger_=juce::Colour::fromRGB(254,163,146);
    static juce::String t(const char* v) {return juce::String::fromUTF8(v);}
    auto buttons() -> std::array<detail::Button*,6> {return {&authorization_,&source_,&location_,&transport_,&cancel_,&copyPath_};}

    [[nodiscard]] const std::filesystem::path& savedPath(const capture::View& v) const noexcept {
        return vocalPair_?v.publishedVocalPair:v.publishedRaw;
    }
    bool allowed(const capture::View& v,Action a) const noexcept {
        using P=capture::PermissionAction;
        using S=capture::Stage;
        if(!v.version || v.next==capture::Need::hidden) return false;
        switch(a) {
            case Action::authorize: return v.permission==P::askSystem;
            case Action::settings: return v.permission==P::showSystemSettings;
            case Action::chooseInput: return v.mayChooseInput;
            case Action::chooseFolder: return v.mayChooseFolder;
            case Action::start: return v.mayStart;
            case Action::stop: return v.mayStop && v.stage==S::recording;
            case Action::cancel: return v.stage==S::opening || v.stage==S::recording || v.stage==S::stopping;
            case Action::copySavedPath: return v.stage==S::saved && !savedPath(v).empty();
            default: return false;
        }
    }
    void dispatch(detail::Intent i) {
        if(!isShowing() || !isEnabled()) return;
        const auto p=port_.lock();
        if(!p) {refresh();return;}
        const auto present=p->snapshot().state;
        if(present.version!=i.revision || !allowed(present,i.action)) {refresh();return;}
        if (i.action==Action::copySavedPath) {
            // This is only the current writer receipt text, not authority to
            // reopen the path or proof of the file currently at that location.
            if (offerSavedPathCopy_) {
                const auto path=displayPath(savedPath(present));
                if (path.isNotEmpty()) juce::SystemClipboard::copyTextToClipboard(path);
            }
            return;
        }
        const auto self=juce::Component::SafePointer<RawCapturePanel>(this);
        p->request(i.action,i.revision);
        if(self) self->refresh();
    }
    static juce::String permissionText(const capture::View& v) {
        using enum capture::Access;
        if(v.permission==capture::PermissionAction::waiting) return t("等待系统授权");
        switch(v.access) {
            case granted: return t("已授权");
            case notDetermined: return t("尚未授权");
            case denied: return t("系统已拒绝");
            case restricted: return t("系统限制");
            case unknown: return t("权限未确认");
        }
        return {};
    }
    static juce::String permissionButton(const capture::View& v) {
        using P=capture::PermissionAction;
        if(v.permission==P::waiting) return t("等待系统");
        if(v.permission==P::askSystem) return t("授权麦克风");
        if(v.permission==P::showSystemSettings) return t("查看系统设置");
        return v.access==capture::Access::granted?t("已授权"):t("麦克风权限");
    }
    juce::String statusText(const capture::View& v,bool haveResult) const {
        using S=capture::Stage;
        using N=capture::Need;
        switch(v.stage) {
            case S::opening: return t("正在准备录音");
            case S::recording: return t(vocalPair_?"录音中 · 干声与湿声":"录音中 · 原始干声");
            case S::stopping: return t("正在停止 · 等待保存");
            case S::aborting: return t("正在取消 · 不保存");
            case S::failed: return t(vocalPair_?"未能保存双轨 · 未生成成品":"未保存录音");
            case S::saved: return haveResult?t(vocalPair_?"已保存 · raw.wav + wet.wav":"已保存 · raw.wav"):t("保存未确认");
            case S::idle: break;
        }
        switch(v.next) {
            case N::permission: return v.input.input?t("麦克风已选 · 尚不能录音"):t("等待麦克风权限");
            case N::input: return t("选择一个输入设备");
            case N::destination: return v.folder.empty()?t("选择本地保存位置"):t("等待目录选择");
            case N::confirm: return t("已准备 · 等待开始");
            default: return t("尚未开始录音");
        }
    }
    static juce::String displayPath(const std::filesystem::path& p) {
        const auto bytes=p.u8string(); // display only; no directory probes or opens
        return bytes.empty()?juce::String{}:
            juce::String::fromUTF8(reinterpret_cast<const char*>(bytes.data()),int(bytes.size()));
    }
    static void content(juce::Label& l,const juce::String& value) {
        l.setText(value,juce::dontSendNotification);
        l.setDescription(value);
        l.setTooltip(value);
    }
    static void setField(juce::TextEditor& box,const juce::String& value) {
        if(box.getText()!=value) {box.setText(value,false); box.setCaretPosition(0);}
        box.setTooltip(value);
    }
    void label(juce::Label& l,const juce::String& value,float size,juce::Colour c,bool bold=false) {
        addAndMakeVisible(l);
        l.setFont(juce::Font(juce::FontOptions(size,bold?juce::Font::bold:juce::Font::plain)));
        l.setColour(juce::Label::textColourId,c);
        l.setMinimumHorizontalScale(.82f);
        content(l,value);
    }
    void button(detail::Button& b,const char* id,int focus) {
        addAndMakeVisible(b);
        b.setComponentID(id);
        b.setExplicitFocusOrder(focus);
        b.setColour(juce::TextButton::buttonColourId,rail_);
        b.setColour(juce::TextButton::textColourOffId,paper_);
        b.send=[this](detail::Intent i){dispatch(i);};
    }
    void field(juce::TextEditor& box,const char* id,const juce::String& title,int focus) {
        addAndMakeVisible(box);
        box.setReadOnly(true);
        box.setComponentID(id);
        box.setTitle(title);
        box.setExplicitFocusOrder(focus);
        box.setColour(juce::TextEditor::backgroundColourId,back_.darker(.22f));
        box.setColour(juce::TextEditor::textColourId,paper_);
        box.setColour(juce::TextEditor::outlineColourId,rail_);
        box.setColour(juce::TextEditor::focusedOutlineColourId,accent_);
        box.setFont(juce::Font(juce::FontOptions(13.f)));
        if(&box==&folder_) box.setTextToShowWhenEmpty(t("未选择位置"),muted_);
    }
    void bind(detail::Button& b,bool attached,const capture::View& v,Action a,const juce::String& caption) {
        const auto enabled=attached && allowed(v,a);
        b.present(enabled?detail::Intent{a,v.version}:detail::Intent{});
        b.setButtonText(caption);
        b.setTitle(caption);
        b.setEnabled(enabled);
    }
    static void row(juce::Rectangle<int> r,juce::Label& name,juce::Component& value,juce::Button& b) {
        name.setBounds(r.removeFromLeft(104));
        b.setBounds(r.removeFromRight(110).reduced(1,7));
        value.setBounds(r.reduced(4,8));
    }

    std::weak_ptr<Port> port_;
    const bool offerSavedPathCopy_,vocalPair_;
    juce::Label title_,format_,permissionLabel_,inputLabel_,folderLabel_,permission_,input_,status_;
    juce::TextEditor folder_,receipt_;
    detail::Button authorization_,source_,location_,transport_,cancel_,copyPath_;
};
} // namespace desktop::raw_capture_panel
