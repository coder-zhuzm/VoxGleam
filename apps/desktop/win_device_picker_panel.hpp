#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "core/rack/wasapi_device_picker.hpp"
#include "apps/desktop/direction_picker_copy.hpp"
#include "apps/desktop/win_mic_privacy_panel.hpp"
#include "apps/desktop/win_capture_interface_preview.hpp"
#if defined(VOXGLEAM_WIN_MIC_CONSENT_HOST) || defined(VOXGLEAM_WIN_MIC_CONSENT_FIXTURE)
#include "apps/desktop/win_mic_consent_check.hpp"
#define VG_HAS_MIC_CONSENT_CHECK 1
#endif
#if defined(VOXGLEAM_WIN_DESTINATION_READ_REVIEW)
#include "apps/desktop/win_destination_read_review.hpp"
#endif
#if defined(VOXGLEAM_WIN_PAIRED_RECEIPT_PREVIEW)
#include "apps/desktop/win_paired_recording_preview.hpp"
#endif
#include <functional>
#include <memory>
#include <thread>

namespace desktop {
// Windows-only optional panel for the default rack. Owned by the JUCE
// message thread. Explicit Refresh reads IMMDevice properties; a separately
// enabled Check reads the system microphone status for this executable only.
class WinDevicePickerPanel final : public juce::Component {
    using Flow=voxgleam::rack::wasapi::Flow;
    using Picker=voxgleam::rack::wasapi::DevicePicker;
    using Read=voxgleam::rack::wasapi::CatalogRead;
public:
    using Reader=std::function<Read(std::stop_token)>;
    struct Readers {
        Reader endpoints;
        WinMicPrivacyPanel::Reader systemPrivacy;
        voxgleam::recording::windows_capture::RefreshPorts capturePreview{};
#if defined(VG_HAS_MIC_CONSENT_CHECK)
        ConsentHostPorts consentCheck{};
#endif
#if defined(VOXGLEAM_WIN_DESTINATION_READ_REVIEW) && defined(VOXGLEAM_WIN_MIC_CONSENT_FIXTURE)
        WinDestinationReadReview::Present fakeFolderChooser{};
#endif
    };
#if defined(_WIN32)
    WinDevicePickerPanel() : WinDevicePickerPanel([](std::stop_token stop) {
        return voxgleam::rack::wasapi::readEndpointCatalog({},stop);
    }) {}
#endif
    explicit WinDevicePickerPanel(Reader reader)
        : WinDevicePickerPanel(Readers{std::move(reader),WinMicPrivacyPanel::sameExecutableReader(),
                                       nativeCapturePreview()
#ifdef VOXGLEAM_WIN_MIC_CONSENT_HOST
                                       ,nativeConsentHostPorts()
#endif
                                      }) {}
    // The same host entry point is used by the isolated fixture, with no
    // native endpoint/permission provider supplied to any synthetic action.
    explicit WinDevicePickerPanel(Readers readers) : reader_(std::move(readers.endpoints)) {
        const auto text=[](const char* s) {return juce::String::fromUTF8(s);};
        addAndMakeVisible(refresh_);
        addAndMakeVisible(input_);
        addAndMakeVisible(output_);
        addAndMakeVisible(note_);
        refresh_.setComponentID("winDevice.refresh");
        refresh_.setButtonText(text("刷新设备"));
        refresh_.setTitle(text("仅列出音频设备，不开启录音或播放"));
        input_.setComponentID("winDevice.input");
        output_.setComponentID("winDevice.output");
        input_.setTitle(text("选择输入"));
        output_.setTitle(text("选择输出"));
        input_.setTextWhenNothingSelected(input_.getTitle());
        output_.setTextWhenNothingSelected(output_.getTitle());
        note_.setComponentID("winDevice.status");
        note_.setMinimumHorizontalScale(.8f);
        refresh_.onClick=[this]{ refresh(); };
        input_.onChange=[this]{ select(Flow::capture,input_); };
        output_.onChange=[this]{ select(Flow::playback,output_); };
#if defined(VG_HAS_MIC_CONSENT_CHECK)
        if (readers.consentCheck.identity && readers.consentCheck.port) {
            consentCheck_=std::make_unique<WinMicConsentCheck>(std::move(readers.consentCheck));
            addAndMakeVisible(*consentCheck_);
        }
#endif
        if (readers.systemPrivacy) {
            privacy_=std::make_unique<WinMicPrivacyPanel>(std::move(readers.systemPrivacy));
            addAndMakeVisible(*privacy_);
        }
        if (readers.capturePreview.reader && readers.capturePreview.executor) {
            capturePreview_=std::make_unique<WinCaptureInterfacePreview>(std::move(readers.capturePreview));
            addAndMakeVisible(*capturePreview_);
#ifdef VOXGLEAM_WIN_EXACT_CONSENT_ROW
            if (consentCheck_) {
                const juce::Component::SafePointer<WinCaptureInterfacePreview> preview(capturePreview_.get());
                consentCheck_->exactRow=[preview] {
                    const auto s=preview?preview->currentConsentRow():WinCaptureInterfacePreview::Selection{};
                    return WinMicConsentCheck::ViewRow{s.catalog,s.slot,s.visit};
                };
#if defined(VOXGLEAM_WIN_DESTINATION_READ_REVIEW)
                WinDestinationReadReview::Present test;
#if defined(VOXGLEAM_WIN_MIC_CONSENT_FIXTURE)
                test=std::move(readers.fakeFolderChooser);
                // The synthetic test target must never launch a real chooser.
                if(!test) test=[](auto complete){complete({});};
#endif
                folderReview_=std::make_unique<WinDestinationReadReview>([preview] {
                    const auto s=preview?preview->currentConsentRow():WinCaptureInterfacePreview::Selection{};
                    return WinDestinationReadReview::Row{s.catalog,s.slot,s.visit};
                },std::move(test));
                addAndMakeVisible(*folderReview_);
                const juce::Component::SafePointer<WinDestinationReadReview> pane(folderReview_.get());
                capturePreview_->folderReviewScopeChanged=[pane](const auto& s) {
                    if(pane) pane->follow({s.catalog,s.slot,s.visit});
                };
#endif
            }
#endif
        }
#if defined(VOXGLEAM_WIN_PAIRED_RECEIPT_PREVIEW)
        if(capturePreview_ && folderReview_ && consentCheck_) {
            pairedPreview_=std::make_unique<WinPairedRecordingPreview>();
            pairedPreview_->setVisible(false);
            addChildComponent(*pairedPreview_);
            addAndMakeVisible(pairedPreviewOpen_);
            pairedPreviewOpen_.setComponentID("winPairedPreview.open");
            pairedPreviewOpen_.setButtonText(t("双轨录音预览"));
            pairedPreviewOpen_.setWantsKeyboardFocus(true);
            pairedPreviewOpen_.onClick=[this] {openPairedPreview();};
            pairedPreview_->onBack=[this] {closePairedPreview(true);};
            folderReview_->onDisplayChange=[this]{refreshPairedReview();};
        }
#endif
        update();
    }
    ~WinDevicePickerPanel() override { worker_.request_stop(); }
    // The parent calls this when departing the page or when it receives a
    // device lost/change receipt. Do not automatically refresh or play.
    void invalidateDeviceInventory() {
        if (privacy_) privacy_->invalidate();
        if (capturePreview_) capturePreview_->invalidateInventory();
        model_.invalidate();
        worker_.request_stop();
        rebuild();
        update();
    }
    void leave() {
        leaving_=true;
        invalidateDeviceInventory();
    }
    [[nodiscard]] bool mayLeave() const noexcept { return leaving_ && !running_; }
    void entered() {
        if (!leaving_ || running_) return;
        leaving_=false;
        update();
    }
    [[nodiscard]] const Picker& selection() const noexcept { return model_; }
    void visibilityChanged() override { syncPrivacyVisibility(); }
    void parentHierarchyChanged() override { syncPrivacyVisibility(); }

    void resized() override {
        auto top=getLocalBounds().removeFromTop(30);
        refresh_.setBounds(top.removeFromRight(96));
        top.removeFromRight(6);
        input_.setBounds(top.removeFromLeft((top.getWidth()-6)/2));
        top.removeFromLeft(6);
        output_.setBounds(top);
        auto noteRow=getLocalBounds().withTrimmedTop(34).removeFromTop(26);
#if defined(VOXGLEAM_WIN_PAIRED_RECEIPT_PREVIEW)
        if(pairedPreview_) {
            pairedPreviewOpen_.setBounds(noteRow.removeFromRight(132).reduced(1));
            pairedPreview_->setBounds(getLocalBounds());
        }
#endif
        note_.setBounds(noteRow);
#if defined(VG_HAS_MIC_CONSENT_CHECK)
        if (consentCheck_) consentCheck_->setBounds(getLocalBounds().withTrimmedTop(capturePreview_?159:68).removeFromTop(64));
#endif
        if (privacy_) privacy_->setBounds(getLocalBounds().withTrimmedTop(68).removeFromTop(105));
        if (capturePreview_)
            capturePreview_->setBounds(getLocalBounds().withTrimmedTop(privacy_?181:68).removeFromTop(86));
#if defined(VOXGLEAM_WIN_DESTINATION_READ_REVIEW)
        if(folderReview_) folderReview_->setBounds(getLocalBounds().withTrimmedTop(230).removeFromTop(62));
#endif
    }

private:
#if defined(VOXGLEAM_WIN_PAIRED_RECEIPT_PREVIEW)
    void openPairedPreview() {
        if(!isShowing() || leaving_ || pairCoversDevicePage_ || !pairedPreview_ ||
           !folderReview_ || folderReview_->pendingPicker()) return;
        refreshPairedReview(); // freeze the actual display-only observation before obscuring its controls
        pairCoversDevicePage_=true;
        const std::array<juce::Component*,9> behind{&refresh_,&input_,&output_,&note_,
            privacy_.get(),capturePreview_.get(),consentCheck_.get(),folderReview_.get(),&pairedPreviewOpen_};
        for(std::size_t index=0;index<behind.size();++index) {
            auto* component=behind[index];
            if(!component) continue;
            covered_[index]={component,component->isVisible(),component->isEnabled(),component->isAccessible()};
            component->setEnabled(false);
            component->setAccessible(false);
            component->setVisible(false);
        }
        pairedPreview_->enter();
        pairedPreview_->toFront(false);
    }
    void closePairedPreview(bool restoreFocus) {
        if(!pairCoversDevicePage_) return;
        pairCoversDevicePage_=false;
        pairedPreview_->leave();
        for(const auto state:std::exchange(covered_,{})) {
            if(!state.component) continue;
            state.component->setAccessible(state.accessible);
            state.component->setEnabled(state.enabled);
            state.component->setVisible(state.visible);
        }
        if(restoreFocus && isShowing() && !leaving_) {
            update(); // restore already-presented state; no refresh/permission/chooser request
            if(pairedPreviewOpen_.isShowing() && pairedPreviewOpen_.isEnabled())
                pairedPreviewOpen_.grabKeyboardFocus();
        }
    }
    void refreshPairedReview() {
        if(!pairedPreview_ || !capturePreview_ || !folderReview_ || !isShowing() || leaving_) return;
        if(pairCoversDevicePage_) {
            // A late invalidation/review callback while behind the pane may
            // retire the frozen observation, never upgrade it or start work.
            pairedPreview_->follow({},WinPairedRecordingPreview::FolderStatus::none);
            return;
        }
        pairedPreviewOpen_.setEnabled(!folderReview_->pendingPicker());
        const auto exact=capturePreview_->currentConsentRow();
        const auto folder=folderReview_->displayReview({exact.catalog,exact.slot,exact.visit});
        using Status=WinPairedRecordingPreview::FolderStatus;
        WinPairedRecordingPreview::Scope scope{exact.catalog,exact.slot,exact.visit,folder.observedVisit};
#if defined(VOXGLEAM_WIN_MIC_CONSENT_FIXTURE)
        if(folder.file) {scope.fixtureVolume=folder.file->volume;scope.fixtureFile=folder.file->file;}
#endif
        pairedPreview_->follow(scope,folder.observedVisit?Status::observed:folder.failed?Status::unavailable:Status::none);
    }
#endif
    static voxgleam::recording::windows_capture::RefreshPorts nativeCapturePreview() {
#if defined(_WIN32) && defined(VOXGLEAM_ENABLE_WINDOWS_CAPTURE_INTERFACE_PREVIEW) && VOXGLEAM_ENABLE_WINDOWS_CAPTURE_INTERFACE_PREVIEW
        using namespace voxgleam::recording::windows_capture;
        return {std::make_shared<NativeRefreshReader>(),systemRefreshExecutor()};
#else
        return {};
#endif
    }
    static juce::String t(const char* s) { return juce::String::fromUTF8(s); }
    void refresh() {
#if defined(VOXGLEAM_WIN_PAIRED_RECEIPT_PREVIEW)
        if(pairCoversDevicePage_) return;
#endif
        if (running_ || leaving_ || !reader_) return;
        if (worker_.joinable()) worker_.join(); // completion callback already arrived
        if (privacy_) privacy_->invalidate();
        const auto revision=model_.beginRefresh();
        rebuild();
        if (!revision) { update(); return; }
        try {
            auto safe=juce::Component::SafePointer<WinDevicePickerPanel>(this);
            auto result=std::make_shared<Read>();
            worker_=std::jthread([safe,revision,result,read=reader_](std::stop_token stop) {
                try { *result=read(stop); }
                catch (...) { result->inventory={voxgleam::rack::InventoryStatus::failed}; }
                juce::MessageManager::callAsync([safe,revision,result] {
                    if (!safe) return;
                    safe->running_=false;
                    if (safe->model_.accept(revision,result->inventory,std::move(result->catalog)))
                        safe->rebuild();
                    safe->update();
                });
            });
            running_=true;
        } catch (...) {
            (void)model_.accept(revision,{voxgleam::rack::InventoryStatus::failed},{});
        }
        update();
    }
    void select(Flow flow,juce::ComboBox& box) {
#if defined(VOXGLEAM_WIN_PAIRED_RECEIPT_PREVIEW)
        if(pairCoversDevicePage_) return;
#endif
        if (!model_.select(revision_,flow,static_cast<std::size_t>(box.getSelectedId())))
            box.setSelectedId(static_cast<int>(model_.selected(flow)),juce::dontSendNotification);
        update();
    }
    static juce::String category(voxgleam::rack::wasapi::EndpointKind kind) {
        using K=voxgleam::rack::wasapi::EndpointKind;
        switch (kind) {
            case K::microphone: return t("麦克风 · ");
            case K::headset: return t("耳麦 · ");
            case K::headphones: return t("耳机 · ");
            case K::speakers: return t("扬声器 · ");
            case K::digital: return t("数字音频 · ");
            case K::line: return t("线路 · ");
            default: return {};
        }
    }
    void rebuild() {
        input_.hidePopup();
        output_.hidePopup();
        input_.clear(juce::dontSendNotification);
        output_.clear(juce::dontSendNotification);
        revision_=model_.revision();
        int id=0;
        for (const auto& row:model_.rows()) {
            ++id;
            const auto label=display(row);
            (row.flow()==Flow::capture?input_:output_).addItem(label,id);
        }
    }
    static juce::String display(const voxgleam::rack::wasapi::EndpointPreviewRow& row) {
        return category(row.kind())+juce::String(row.label().c_str());
    }
    void update() {
#if defined(VOXGLEAM_WIN_PAIRED_RECEIPT_PREVIEW)
        if(pairCoversDevicePage_) {
            if(isShowing() && !leaving_) return;
            closePairedPreview(false);
        }
#endif
        using S=Picker::State;
        refresh_.setEnabled(!running_ && !leaving_);
        input_.setEnabled(input_.getNumItems()>0);
        output_.setEnabled(output_.getNumItems()>0);
        auto text=t("未选择设备 · 未开启录音或耳返");
        switch (model_.state()) {
            case S::idle: break;
            case S::scanning: text=t("正在读取设备列表 · 不会开启音频"); break;
            case S::expired: text=t("设备列表已失效，请刷新后重新选择"); break;
            case S::denied: text=t("Windows 拒绝读取设备列表 · 未开启音频"); break;
            case S::unavailable: text=t("无法读取设备列表 · 未开启音频"); break;
            case S::listed:
                text=direction_copy::selection(input_.getNumItems()>0,output_.getNumItems()>0,
                                               model_.selected(Flow::capture)!=0,model_.selected(Flow::playback)!=0);
                if (model_.containerHint()==voxgleam::rack::wasapi::ContainerRelation::different)
                    text+=t(" · 未启用跨设备耳返");
                break;
        }
        note_.setText(text,juce::dontSendNotification);
        note_.setTooltip(text);
        if (privacy_) {
            const auto slot=model_.selected(Flow::capture);
            const auto rows=model_.rows();
            // Display only. Never pass a native ID, write a picker permission,
            // change either selection or use this result for a recording route.
            privacy_->followSelection({model_.revision(),slot,slot && slot<=rows.size()
                ? display(rows[slot-1]) : juce::String{}});
        }
        syncPrivacyVisibility();
    }
    void syncPrivacyVisibility() {
        // An exclusive device tab starts hidden. Toggle the child explicitly
        // so its own visibility notifications refresh its Check affordance.
        // While a departing inventory waits for acknowledgement this must
        // stay hidden even if the device page remains on screen.
        const bool active=isShowing() && !leaving_;
#if defined(VOXGLEAM_WIN_PAIRED_RECEIPT_PREVIEW)
        if(pairCoversDevicePage_) {
            if(active) return;
            closePairedPreview(false);
        }
#endif
#if defined(VG_HAS_MIC_CONSENT_CHECK)
        if (consentCheck_) {
            consentCheck_->setVisible(active);
            consentCheck_->updateScope(active && consentCheck_->isShowing(),model_.revision(),model_.selected(Flow::capture));
        }
#endif
        if (privacy_) privacy_->setVisible(active);
        if (capturePreview_) capturePreview_->ownerVisible(active);
#if defined(VOXGLEAM_WIN_DESTINATION_READ_REVIEW)
        if(folderReview_) {
            folderReview_->setVisible(active);
            if(!active) folderReview_->follow({});
        }
#endif
#if defined(VOXGLEAM_WIN_PAIRED_RECEIPT_PREVIEW)
        if(pairedPreview_) {
            pairedPreviewOpen_.setEnabled(active);
            if(active) refreshPairedReview();
            else pairedPreview_->leave();
        }
#endif
    }

    Reader reader_;
    Picker model_;
    Picker::Revision revision_{};
    juce::TextButton refresh_;
    juce::ComboBox input_,output_;
    juce::Label note_;
    std::unique_ptr<WinMicPrivacyPanel> privacy_;
    std::unique_ptr<WinCaptureInterfacePreview> capturePreview_;
#if defined(VOXGLEAM_WIN_DESTINATION_READ_REVIEW)
    std::unique_ptr<WinDestinationReadReview> folderReview_;
#endif
#if defined(VG_HAS_MIC_CONSENT_CHECK)
    std::unique_ptr<WinMicConsentCheck> consentCheck_;
#endif
#if defined(VOXGLEAM_WIN_PAIRED_RECEIPT_PREVIEW)
    struct CoveredChild {juce::Component* component{};bool visible{},enabled{},accessible{};};
    std::array<CoveredChild,9> covered_{};
    bool pairCoversDevicePage_{};
    juce::TextButton pairedPreviewOpen_;
    std::unique_ptr<WinPairedRecordingPreview> pairedPreview_;
#endif
    bool running_{},leaving_{};
    std::jthread worker_;
};
}

#undef VG_HAS_MIC_CONSENT_CHECK
