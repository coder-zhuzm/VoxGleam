// SPDX-License-Identifier: MIT
#pragma once
#include "apps/desktop/win_reviewed_pair_presenter.hpp"
#include "core/recording/windows_pair_publication_receipt.hpp"
#include <juce_gui_basics/juce_gui_basics.h>

namespace desktop {

// Projects a receipt only after its worker transports it with the exact
// Presenter ticket which originated that native command. Terminal means
// separate capture-owner positive settlement, not just the writer's result.
// No path, retry, permission source, or native file operation at this seam.
[[nodiscard]] inline bool presentWindowsPairWriterReceipt(
    win_reviewed_pair_presenter::Presenter& presenter,
    const win_reviewed_pair_presenter::Ticket& exact,
    voxgleam::recording::windows_pair_publication::Receipt receipt,bool terminal) noexcept {
    namespace ui=win_reviewed_pair_presenter;
    using Outcome=voxgleam::recording::windows_pair_publication::Outcome;
    ui::Outcome proof=ui::Outcome::unobserved;
    switch(receipt.outcome) {
        case Outcome::unobserved: break;
        case Outcome::confirmedNoRename: proof=ui::Outcome::confirmedNoRename;break;
        case Outcome::admittedUnverified: proof=ui::Outcome::renameAdmittedUnknown;break;
        case Outcome::verifiedPair: proof=ui::Outcome::verifiedExactPair;break;
    }
    return presenter.settle({exact,proof,terminal,receipt.frames});
}

// Same-window, explicitly opened review pane in the private Workbench.
// There is no Start callback in this host, even when showing future owner
// receipts. Mounting, following a selection and refreshing text are inert.
class WinPairedRecordingPreview final : public juce::Component,private juce::Timer {
public:
    using Presenter=win_reviewed_pair_presenter::Presenter;
    struct Scope {
        std::uint64_t catalog{},row{},visit{},folderVisit{};
#if defined(VOXGLEAM_WIN_MIC_CONSENT_FIXTURE)
        std::uint64_t fixtureVolume{};
        std::array<std::uint8_t,16> fixtureFile{};
#endif
        friend bool operator==(const Scope&,const Scope&)=default;
        [[nodiscard]] explicit operator bool() const noexcept {return catalog && row && visit;}
    };
    enum class FolderStatus { none, observed, unavailable };

    WinPairedRecordingPreview() {
        setOpaque(true);
        setComponentID("winPairedPreview.pane");
        addAndMakeVisible(title_);addAndMakeVisible(input_);addAndMakeVisible(folder_);
        addAndMakeVisible(boundary_);addAndMakeVisible(receipt_);addAndMakeVisible(start_);addAndMakeVisible(back_);
        title_.setText(text("干声 / 湿声录音预览"),juce::dontSendNotification);
        title_.setFont(title_.getFont().boldened().withHeight(23.0f));
        for(auto* label:{&title_,&input_,&folder_,&receipt_})
            label->setColour(juce::Label::textColourId,juce::Colour::fromRGB(232,238,242));
        boundary_.setColour(juce::Label::textColourId,juce::Colour::fromRGB(176,196,208));
        title_.setComponentID("winPairedPreview.title");
        input_.setComponentID("winPairedPreview.input");
        folder_.setComponentID("winPairedPreview.folder");
        boundary_.setComponentID("winPairedPreview.boundary");
        receipt_.setComponentID("winPairedPreview.receipt");
        start_.setComponentID("winPairedPreview.start");
        back_.setComponentID("winPairedPreview.back");
        back_.setButtonText(text("返回设备页"));
        start_.setButtonText(text("开始录音"));
        start_.setTooltip(text("该预览仅供核对。仍需本应用的实际权限、录音通道及目标目录独立确认。"));
        start_.setEnabled(false); // No onClick, no transport provider.
        back_.onClick=[this]{if(onBack)onBack();};
        boundary_.setText(text("仅供核对。应用权限诊断和只读目录观察不代表允许录音或写入。"),juce::dontSendNotification);
        render();
    }
    ~WinPairedRecordingPreview() override {stopTimer();}

    std::function<void()> onBack;
    void enter() {
        setVisible(true);
        render();
        if(isShowing()) {startTimerHz(8);back_.grabKeyboardFocus();}
    }
    void leave() {
        stopTimer();
#if defined(VOXGLEAM_WIN_MIC_CONSENT_FIXTURE)
        receiptOwner_.reset();
        receiptReview_.reset();
#endif
        scope_={};folderState_=FolderStatus::none;
        setVisible(false);
        render();
    }
    void follow(Scope selected,FolderStatus observedFolder) {
#if defined(VOXGLEAM_WIN_MIC_CONSENT_FIXTURE)
        if(scope_!=selected || folderState_!=observedFolder) {
            receiptOwner_.reset();receiptReview_.reset();
        }
#endif
        scope_=selected;
        folderState_=selected?observedFolder:FolderStatus::none;
        render();
    }
    [[nodiscard]] Scope currentReviewScope() const noexcept {return scope_;}
#if defined(VOXGLEAM_WIN_MIC_CONSENT_FIXTURE)
    // The fake review worker independently provides this joined snapshot.
    // The real private profile has no trusted same-app joined authority,
    // so has NO receipt attachment API. UI visits are not Windows epochs.
    struct FixtureJoin {
        Scope mounted;
        win_reviewed_pair_presenter::Review reviewed;
    };
    [[nodiscard]] bool attachFixtureReceiptOwner(const FixtureJoin& joined,std::shared_ptr<const Presenter> owner,
        std::shared_ptr<const win_reviewed_pair_presenter::Review> exactReview) {
        const auto& exact=joined.mounted;
        if(!isShowing() || !exact || !exact.folderVisit || !exact.fixtureVolume || exact!=scope_ ||
           folderState_!=FolderStatus::observed || !owner || !owner->displays(exactReview)) return false;
        const auto& expected=joined.reviewed;
        const auto& actual=*exactReview;
        // Compare complete independently observed app/window/user/policy,
        // endpoint+channel, format review action, and exact selected folder.
        if(expected.app!=actual.app || expected.input!=actual.input ||
           expected.format.gesture!=actual.format.gesture || expected.format.view!=actual.format.view ||
           expected.format.format!=actual.format.format || expected.folder!=actual.folder ||
           // The fake selector explicitly maps its selected slot to input key.
           // No production claim is made about a WinRT row's numeric IDs.
           expected.input.input!=exact.row || expected.input.catalog!=exact.catalog ||
           expected.folder.volume!=exact.fixtureVolume || expected.folder.file!=exact.fixtureFile) return false;
        receiptOwner_=std::move(owner);
        receiptReview_=std::move(exactReview);
        render();
        return true;
    }
#endif
    void paint(juce::Graphics& g) override {
        g.fillAll(juce::Colour::fromRGB(25,29,35));
        auto card=getLocalBounds().toFloat().reduced(7.0f);
        g.setColour(juce::Colour::fromRGB(32,38,46));
        g.fillRoundedRectangle(card,12.0f);
        g.setColour(juce::Colour::fromRGB(57,73,85));
        g.drawRoundedRectangle(card,12.0f,1.0f);
    }
    void resized() override {
        auto r=getLocalBounds().reduced(16,13);
        auto header=r.removeFromTop(33);
        back_.setBounds(header.removeFromRight(120).reduced(2));
        title_.setBounds(header);
        input_.setBounds(r.removeFromTop(27));
        folder_.setBounds(r.removeFromTop(33));
        boundary_.setBounds(r.removeFromTop(49));
        auto actions=r.removeFromBottom(34);
        start_.setBounds(actions.removeFromLeft(110).reduced(2));
        receipt_.setBounds(r.removeFromTop(58));
    }
private:
    static juce::String text(const char* s) {return juce::String::fromUTF8(s);}
    void timerCallback() override {if(!isShowing()) leave();else render();}
    void render() {
        input_.setText(text(scope_?"输入：设备页已选定当前麦克风":"输入：请返回设备页选择麦克风"),juce::dontSendNotification);
        folder_.setText(text(folderState_==FolderStatus::observed?
            "保存目录：仅完成只读观察，尚未授权创建":
            folderState_==FolderStatus::unavailable?"保存目录：只读核对未通过":"保存目录：尚未只读核对"),
            juce::dontSendNotification);
        std::string_view value="当前没有可核对的保存回执；此预览不会发起录音。";
#if defined(VOXGLEAM_WIN_MIC_CONSENT_FIXTURE)
        if(const auto owner=receiptOwner_.lock();owner && owner->displays(receiptReview_.lock())) value=owner->copy();
#endif
        receipt_.setText(juce::String::fromUTF8(value.data(),static_cast<int>(value.size())),juce::dontSendNotification);
    }
    Scope scope_;
    FolderStatus folderState_{FolderStatus::none};
#if defined(VOXGLEAM_WIN_MIC_CONSENT_FIXTURE)
    std::weak_ptr<const Presenter> receiptOwner_;
    std::weak_ptr<const win_reviewed_pair_presenter::Review> receiptReview_;
#endif
    juce::Label title_,input_,folder_,boundary_,receipt_;
    juce::TextButton start_,back_;
};
} // namespace desktop
