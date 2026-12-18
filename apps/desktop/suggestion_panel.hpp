#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "core/recommend/suggestion.hpp"
#include "core/use_case/suggestion_snapshot.hpp"
#include "core/use_case/suggestion_file.hpp"
#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace desktop {
namespace localSuggestion = voxgleam::recommend::suggestion;
namespace snapshots = voxgleam::app::suggestion_snapshot;
namespace files = voxgleam::app::suggestion_file;

// A workbench-owned Target, on the message thread, must outlive this panel.
// Only construct for a real isolated offline draft. Do not derive "stopped"
// from absence of telemetry, copy the live rack, or give this panel to an
// audio callback. Every external target/transport edit must bump revision and
// call refreshTarget(). The panel never starts audio or authorizes model calls.
class SuggestionPanel final : public juce::Component, private juce::TableListBoxModel {
    using Target = localSuggestion::Target;
    using Ticket = localSuggestion::Ticket;
    using Error = localSuggestion::Error;
    using Hint = localSuggestion::Hint;
    using Transport = localSuggestion::Transport;
    using Params = voxgleam::dsp::Params;
    using String = juce::String;
    using Colour = juce::Colour;
    static String tx(const char* s) { return String::fromUTF8(s); }

    // Reject a whole overlong insertion, never truncate it into valid JSON.
    class PasteEditor final : public juce::TextEditor {
    public:
        std::function<void()> oversize;
        void insertTextAtCaret(const String& text) override {
            const auto kept = getTotalNumChars() - getHighlightedRegion().getLength();
            if (text.length() > 4096 - kept) {
                if (oversize) oversize();
                return;
            }
            juce::TextEditor::insertTextAtCaret(text);
        }
    };
    class ActionButton : public juce::TextButton {
    public:
        using juce::TextButton::TextButton;
        bool keyPressed(const juce::KeyPress& key) override {
            if (isEnabled() && key.isKeyCode(juce::KeyPress::spaceKey)) {
                triggerClick();
                return true;
            }
            return juce::TextButton::keyPressed(key);
        }
        void paintOverChildren(juce::Graphics& g) override {
            if (hasKeyboardFocus(false)) {
                g.setColour(juce::Colour::fromRGB(247,199,116));
                g.drawRoundedRectangle(getLocalBounds().reduced(2).toFloat(),4.f,1.5f);
            }
        }
    };
    // JUCE's default triggerClick() posts a command which looks up the
    // callback later. Queue the action bound to the displayed review instead;
    // even re-validating identical JSON creates a different decision.
    class ReviewButton final : public ActionButton {
    public:
        using ActionButton::ActionButton;
        void triggerClick() override {
            if (!isShowing() || !isEnabled() || !onClick) return;
            juce::MessageManager::callAsync([safe=SafePointer<ReviewButton>(this),click=onClick] {
                if (safe && safe->isShowing() && safe->isEnabled()) click();
            });
        }
    };
public:
    explicit SuggestionPanel(Target& target) : target_(target), review_(target) {
        setTitle(tx("离线参数建议"));
        setFocusContainerType(FocusContainerType::focusContainer);
        configureLabel(title_, tx("离线建议"), paper, 17.f);
        configureLabel(mode_, tx("手动粘贴 · 来源未核验"), quiet);
        mode_.setTitle(tx("手动输入；不验证外部回复来源，也不请求模型"));
        mode_.setMinimumHorizontalScale(.74f);
        mode_.setJustificationType(juce::Justification::centredRight);
        configureLabel(inputLabel_, tx("建议 JSON"), quiet);
        configureLabel(count_, {}, quiet);
        count_.setJustificationType(juce::Justification::centredRight);
        configureLabel(resultLabel_, tx("参数差异"), quiet);
        resultLabel_.setComponentID("suggest.diff-caption");
        configureLabel(status_, {}, quiet);
        status_.setComponentID("suggest.status");
        status_.setMinimumHorizontalScale(.76f);

        addAndMakeVisible(input_);
        input_.setTitle(tx("建议 JSON，粘贴后按校验，也可打开本地参数文件"));
        input_.setComponentID("suggest.input");
        input_.setExplicitFocusOrder(1);
        input_.setMultiLine(true,true);
        input_.setReturnKeyStartsNewLine(true);
        input_.setTabKeyUsedAsCharacter(false);
        input_.setScrollbarsShown(true);
        input_.setIndents(9,8);
        input_.setFont(juce::Font(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(),14.f,juce::Font::plain)));
        input_.setColour(juce::TextEditor::backgroundColourId, well);
        input_.setColour(juce::TextEditor::outlineColourId, border);
        input_.setColour(juce::TextEditor::focusedOutlineColourId, mint);
        input_.setColour(juce::TextEditor::textColourId, paper);
        input_.setColour(juce::CaretComponent::caretColourId, mint);
        input_.setTextToShowWhenEmpty(tx("粘贴 JSON…"), quiet);
        input_.onTextChange = [this] {
            if (fileOpened_) { fileOpened_=false; updateMode(); }
            const auto bytes = input_.getText().getNumBytesAsUTF8();
            count_.setText(String(static_cast<int>(bytes))+" / 4096 B", juce::dontSendNotification);
            if (showingProblem_) notice(tx("内容已变更，请重新校验"));
            if (noChangeRevision_) {
                // Exiting an empty result changes only presentation. In
                // particular, don't expire a Validate click already queued
                // for the newly edited input by JUCE.
                noChangeRevision_.reset();
                refreshRows();
                notice(tx("内容已变更，请重新校验"));
            } else if (preview_ && input_.getText()!=reviewedText_) {
                clearPreview();
                notice(tx("内容已变更，请重新校验"));
            }
            updateButtons();
        };
        input_.oversize = [this] {
            clearPreview();
            rejectedInsertion_=true;
            rejectedText_=input_.getText();
            notice(tx("超过 4096 字节，未粘贴"),true);
            updateButtons();
        };
        count_.setText("0 / 4096 B", juce::dontSendNotification);

        addAndMakeVisible(table_);
        table_.setTitle(tx("参数差异，显示修改前与建议值"));
        table_.setComponentID("suggest.diff");
        table_.setExplicitFocusOrder(3);
        table_.setWantsKeyboardFocus(true);
        table_.setColour(juce::ListBox::backgroundColourId, well);
        table_.getHeader().setColour(juce::TableHeaderComponent::backgroundColourId, strip);
        table_.getHeader().setColour(juce::TableHeaderComponent::textColourId, paper);
        table_.getHeader().setColour(juce::TableHeaderComponent::outlineColourId, border);
        table_.setRowHeight(24);
        table_.setHeaderHeight(27);
        table_.setOutlineThickness(1);
        table_.setColour(juce::ListBox::outlineColourId,border);
        constexpr auto flags=juce::TableHeaderComponent::visible;
        table_.getHeader().addColumn(tx("参数"),1,150,80,500,flags);
        table_.getHeader().addColumn(tx("当前"),2,82,60,300,flags);
        table_.getHeader().addColumn(tx("建议"),3,82,60,300,flags);

        configureButton(validate_,"suggest.validate",2,false);
        configureButton(apply_,"suggest.apply",4,true);
        configureButton(discard_,"suggest.discard",5,false);
        discard_.setTitle(tx("放弃未应用的预览，保留输入及当前草稿"));
        discard_.setTooltip(discard_.getTitle());
        configureButton(undo_,"suggest.undo",6,false);
        undo_.setTitle(tx("撤回上一次已应用的修改"));
        configureButton(save_,"suggest.save",7,false);
        save_.setTitle(tx("将已确认的离线草稿另外保存为新 JSON；不会覆盖"));
        save_.onClick=[this]{ chooseSave(); };
        configureButton(open_,"suggest.open",8,false);
        open_.setTitle(tx("打开一个本地 JSON 建议，仅预览参数差异"));
        open_.onClick=[this]{ chooseOpen(); };
        configureButton(copy_,"suggest.copy-draft",9,false);
        copy_.setTitle(tx("复制已应用草稿的白名单参数；不含音频、路径和总增益，不发送"));
        copy_.setTooltip(copy_.getTitle());
        copy_.onClick=[this]{ copyApprovedDraft(); };
        refreshTarget();
        if (available()) notice(tx("粘贴后校验；应用前不会写入。"));
    }
    ~SuggestionPanel() override { cancelFilePicks(); table_.setModel(nullptr); }

    // Production binds the cheap owner check and an on-demand file revision
    // check. Isolated synthetic drafts may omit them; Review still checks
    // explicit transport state, revision, typed fields, and local confirmation.
    void bindReviewGuards(std::function<bool()> ownerAllows, std::function<bool()> sourceStillCurrent) {
        ownerAllows_=std::move(ownerAllows);
        sourceStillCurrent_=std::move(sourceStillCurrent);
        updateButtons();
    }
    void refreshActions() { updateButtons(); }
    // Presentation only. The render owner still enforces its own scope.
    [[nodiscard]] bool hasUnappliedPreview() const noexcept { return bool(preview_); }
    void setFeatureCopyObserved(bool observed) {
        featureCopyObserved_=observed;
        updateMode();
    }
    void revokeReviewContext() {
        cancelFilePicks();
        fileOpened_=false;
        setFeatureCopyObserved(false);
        if (preview_ || noChangeRevision_) clearPreview();
        updateButtons();
    }

    // Called on the same control thread after authoritative changes. Do not
    // infer original values or restore a snapshot over a later owner edit.
    void refreshTarget() {
        if (applied_ && (target_.revision!=applied_->revision+1 || target_.params!=applied_->after))
            applied_.reset();
        if (!available()) {
            clearPreview();
            notice(lockReason(),true);
        } else if ((preview_ && (target_.revision!=preview_->revision || target_.params!=preview_->before)) ||
                   (noChangeRevision_ && target_.revision!=*noChangeRevision_)) {
            clearPreview();
            notice(tx("草稿已变化，请重新校验"),true);
        } else if (wasLocked_) {
            notice(tx("已解锁，请重新校验"));
        }
        wasLocked_=!available();
        showDiff();
        updateButtons();
    }

    // Call when leaving this view to discard pending paste and preview. Undo
    // is project-scoped; destroy the panel when the draft context is replaced.
    void clearPaste() {
        cancelFilePicks();
        fileOpened_=false;
        updateMode();
        clearPreview();
        rejectedInsertion_=false;
        rejectedText_.clear();
        input_.clear();
        count_.setText("0 / 4096 B",juce::dontSendNotification);
        notice(available() ? tx("粘贴后校验；应用前不会写入。") : lockReason(),!available());
        updateButtons();
    }
    void focusPaste() { if (input_.isEnabled()) input_.grabKeyboardFocus(); }
    void visibilityChanged() override {
        if (!isShowing()) cancelFilePicks();
        updateButtons();
    }

    void paint(juce::Graphics& g) override {
        g.fillAll(canvas);
        g.setColour(strip); g.fillRect(getLocalBounds().removeFromTop(48));
        g.setColour(border);
        g.drawHorizontalLine(47,0.f,static_cast<float>(getWidth()));
        g.drawHorizontalLine(getHeight()-53,0.f,static_cast<float>(getWidth()));
    }
    void paintOverChildren(juce::Graphics& g) override {
        if (rows_.empty()) {
            g.setColour(quiet); g.setFont(13.f);
            g.drawText(tx("暂无差异"),table_.getBounds().withTrimmedTop(27),
                       juce::Justification::centred,true);
        }
    }
    void resized() override {
        auto r=getLocalBounds();
        auto head=r.removeFromTop(48).reduced(14,0);
        title_.setBounds(head.removeFromLeft(82));
        discard_.setBounds(head.removeFromLeft(88).reduced(2,9));
        mode_.setBounds(head);
        auto bar=r.removeFromBottom(53).reduced(14,10);
        apply_.setBounds(bar.removeFromRight(86));
        bar.removeFromRight(6);
        undo_.setBounds(bar.removeFromRight(70));
        bar.removeFromRight(6);
        validate_.setBounds(bar.removeFromRight(70));
        bar.removeFromRight(9);
        status_.setBounds(bar);
        r.reduce(14,9);
        const bool stacked=getWidth()<630;
        auto paste=stacked ? r.removeFromTop(r.getHeight()*43/100) : r.removeFromLeft(r.getWidth()/2);
        if (stacked) r.removeFromTop(7);
        else { paste.removeFromRight(7); r.removeFromLeft(7); }
        auto caption=paste.removeFromTop(26);
        count_.setBounds(caption.removeFromRight(92));
        open_.setBounds(caption.removeFromRight(110).reduced(3,1));
        inputLabel_.setBounds(caption);
        input_.setBounds(paste);
        auto diffCaption=r.removeFromTop(26);
        save_.setBounds(diffCaption.removeFromRight(94).reduced(0,1));
        diffCaption.removeFromRight(5);
        copy_.setBounds(diffCaption.removeFromRight(94).reduced(0,1));
        diffCaption.removeFromRight(5);
        resultLabel_.setBounds(diffCaption);
        table_.setBounds(r);
        const auto units=(std::clamp)(r.getWidth()/4,60,144);
        table_.getHeader().setColumnWidth(2,units);
        table_.getHeader().setColumnWidth(3,units);
        table_.getHeader().setColumnWidth(1,(std::max)(80,r.getWidth()-units*2-18));
    }
private:
    static inline const auto canvas=Colour::fromRGB(15,25,28);
    static inline const auto strip=Colour::fromRGB(23,36,40);
    static inline const auto paper=Colour::fromRGB(225,236,231);
    static inline const auto quiet=Colour::fromRGB(155,176,174);
    static inline const auto border=Colour::fromRGB(53,72,75);
    static inline const auto well=Colour::fromRGB(12,22,25);
    static inline const auto mint=Colour::fromRGB(177,246,161);
    static inline const auto amber=Colour::fromRGB(247,199,116);

    void updateMode() {
        mode_.setText(fileOpened_ ? tx("本地参数文件 · 来源未核验") :
                      featureCopyObserved_ ? tx("本窗曾复制特征 · 回复来源未核验") :
                                             tx("手动粘贴 · 来源未核验"),juce::dontSendNotification);
    }
    bool available() const {
        return target_.recording==Transport::stopped && target_.streaming==Transport::stopped;
    }
    String lockReason() const {
        if (target_.recording==Transport::active) return tx("录音中，参数锁定");
        if (target_.streaming==Transport::active) return tx("推流中，参数锁定");
        return tx("录音／推流状态未知，参数锁定");
    }
    void configureLabel(juce::Label& l, const String& text, Colour colour, float size=13.f) {
        l.setColour(juce::Label::textColourId,colour);
        l.setFont(juce::Font(juce::FontOptions(size)));
        l.setBorderSize(juce::BorderSize<int>(0));
        l.setText(text, juce::dontSendNotification);
        addAndMakeVisible(l);
    }
    void configureButton(juce::TextButton& b,const char* id,int order,bool primary) {
        b.setComponentID(id);
        b.setExplicitFocusOrder(order);
        b.setWantsKeyboardFocus(true);
        b.setColour(juce::TextButton::buttonColourId,primary?mint:strip);
        b.setColour(juce::TextButton::textColourOffId,primary?well:paper);
        if (primary) b.getProperties().set("primary",true);
        addAndMakeVisible(b);
    }
    void notice(const String& text,bool warning=false) {
        showingProblem_=false;
        status_.setColour(juce::Label::textColourId,warning?amber:quiet);
        status_.setText(text,juce::dontSendNotification);
        status_.setTooltip(text); // Full diagnostic remains visible when compact status text is clipped.
    }
    void clearPreview() {
        review_.cancel();
        preview_.reset();
        noChangeRevision_.reset();
        reviewedText_.clear();
        showDiff();
    }
    static String describe(Error e) {
        switch(e) {
            case Error::tooLarge: return tx("上限 4096 字节");
            case Error::syntax: return tx("JSON 格式无效");
            case Error::unsupportedVersion: return tx("仅支持版本 1");
            case Error::forbidden: return tx("包含不允许的字段");
            case Error::duplicate: return tx("参数重复");
            case Error::outOfRange: return tx("参数超出允许范围");
            case Error::noChange: return tx("与当前参数相同");
            case Error::stale: return tx("草稿已变化，请重新校验");
            case Error::exhausted: return tx("请重开草稿");
            default: return tx("未修改任何参数");
        }
    }
    static String describeRange(std::string_view parameter,double low,double high) {
        const auto number=[](double x) { return String(x,1).trimCharactersAtEnd("0").trimCharactersAtEnd("."); };
        auto message=String::fromUTF8(parameter.data(),static_cast<int>(parameter.size()))+
                     tx(" 范围 ")+number(low)+tx(" 至 ")+number(high);
        if (parameter=="hpfHz") message+=tx(" 或 null");
        return message;
    }
    static String describeProblem(Error error,std::string_view key,double low,double high,Hint hint) {
        if (key.empty()) return describe(error);
        if (hint==Hint::decimal) {
            const auto field=String::fromUTF8(key.data(),static_cast<int>(key.size()));
            return field+(key=="hpfHz" ? tx(" 用数字（≤6 位小数）或 null")
                                        : tx(" 用数字（≤6 位小数），不加引号或指数"));
        }
        if (hint==Hint::eqNeedsFrequency) {
            const auto band=key.starts_with("eq[0].") ? "EQ 1" : "EQ 2";
            return String(band)+tx(" 先设频率 40–16000 Hz，或增益设为 0");
        }
        return error==Error::outOfRange ? describeRange(key,low,high) : describe(error);
    }
    static String describeFileProblem(const files::Result& found) {
        const auto& issue=found.problem;
        auto message=describeProblem(found.validation,issue.parameter,issue.low,issue.high,issue.hint);
        if (issue.line) message=tx("第 ")+String(static_cast<int>(issue.line))+tx(" 行 · ")+message;
        return message+tx(" · 未打开");
    }
    bool inOwnerReview() const { return !ownerAllows_ || ownerAllows_(); }
    bool authorizeReviewAction(bool needsCurrentSource) {
        if (!available()) { refreshTarget(); return false; }
        if (!inOwnerReview()) {
            clearPreview();
            notice(tx("当前不能审阅草稿"),true);
            updateButtons();
            return false;
        }
        // Sticky per pane. Once the inspected WAV changed, reopen it instead
        // of silently accepting another revision. Undo is only an in-memory
        // revert of the same last application; it needs no source read.
        if (needsCurrentSource && (sourceLocked_ || (sourceStillCurrent_ && !sourceStillCurrent_()))) {
            sourceLocked_=true;
            setFeatureCopyObserved(false);
            clearPreview();
            notice(tx("干声已变化，请重新打开"),true);
            updateButtons();
            return false;
        }
        return true;
    }
    void updateButtons() {
        const auto can=available() && inOwnerReview();
        const auto canReview=can && !openPick_ && !savePick_;
        const auto canStage=canReview && !sourceLocked_;
        const auto bytes=input_.getText().getNumBytesAsUTF8();
        if (rejectedInsertion_ && input_.getText()!=rejectedText_) {
            rejectedInsertion_=false;
            rejectedText_.clear();
        }
        validate_.setEnabled(canStage && bytes>0 && !rejectedInsertion_);
        apply_.setEnabled(canStage && bool(preview_) && input_.getText()==reviewedText_);
        discard_.setVisible(bool(preview_));
        discard_.setEnabled(canReview && bool(preview_));
        undo_.setEnabled(canReview && !preview_ && bool(applied_));
        save_.setEnabled(canSave() && !savePick_ && !openPick_);
        copy_.setEnabled(canSave() && !savePick_ && !openPick_);
        open_.setEnabled(canOpen() && !openPick_);
    }

    bool canSave() const {
        // Saving never approves the currently unconfirmed preview. The
        // visible diff must be the still-current, explicitly applied draft.
        return isShowing() && !preview_ && inOwnerReview() && !sourceLocked_ &&
               snapshots::isCurrent(target_,applied_);
    }
    void copyApprovedDraft() {
        if (savePick_ || openPick_ || !canSave() || !authorizeReviewAction(true)) return;
        try {
            const auto snapshot=snapshots::AcceptedDraft::capture(target_,applied_);
            const auto text=snapshot ? snapshot->forAgentContext(target_,applied_,
                localSuggestion::Consent::confirmedLocally) : std::nullopt;
            if (!text) { notice(tx("无法复制当前草稿"),true); return; }
            juce::SystemClipboard::copyTextToClipboard(String::fromUTF8(text->c_str()));
            notice(tx("已复制草稿数值 · 未发送"));
        } catch (...) {
            notice(tx("草稿未复制"),true);
        }
    }
    void cancelSavePick() {
        savePick_.reset(); // Disarm before disposing of a live dialog/callback.
        saveChooser_.reset();
    }
    void chooseSave() {
        if (savePick_ || openPick_ || !canSave() || !authorizeReviewAction(true)) return;
        try {
            auto shot=snapshots::AcceptedDraft::capture(target_,applied_);
            if (!shot) { notice(tx("草稿无法另存"),true); return; }
            savePick_=std::make_shared<const snapshots::AcceptedDraft>(std::move(*shot));
            const auto fallback=juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
                .getChildFile("VoxGleam-Draft-Parameters.json");
            // Use the in-app JUCE picker on every OS; do not spawn an
            // external chooser or use the clipboard/DAW to deliver a file.
            saveChooser_=std::make_unique<juce::FileChooser>(
                tx("另存草稿参数 · 新 JSON"),fallback,"*.json",false);
            updateButtons();
            saveChooser_->launchAsync(juce::FileBrowserComponent::saveMode |
                                      juce::FileBrowserComponent::canSelectFiles,
                [safe=SafePointer<SuggestionPanel>(this),shot=savePick_](const juce::FileChooser& finished) {
                    if (!safe) return;
                    const auto chosen=finished.getResult();
                    juce::MessageManager::callAsync([safe,shot,chosen] {
                        if (safe) safe->finishSave(shot,chosen);
                    });
                });
        } catch (...) {
            cancelSavePick();
            notice(tx("未保存 · 无法打开文件选择器"),true);
            updateButtons();
        }
    }
    void finishSave(const std::shared_ptr<const snapshots::AcceptedDraft>& shot,const juce::File& chosen) {
        if (!shot || shot!=savePick_) return; // A late old callback cannot commit or close a new dialog.
        cancelSavePick();
        if (!isShowing()) return;
        if (chosen==juce::File()) {
            notice(tx("已取消 · 未保存"));
        } else if (!canSave() || !shot->current(target_,applied_) || !authorizeReviewAction(true)) {
            notice(tx("干声或草稿已变化 · 未保存"),true);
        } else {
#if JUCE_WINDOWS
            const std::filesystem::path path(chosen.getFullPathName().toWideCharPointer());
#else
            const std::filesystem::path path(chosen.getFullPathName().toRawUTF8());
#endif
            const auto outcome=snapshots::saveNew(path,*shot,[this,&shot] {
                return canSave() && shot->current(target_,applied_) &&
                       (!sourceStillCurrent_ || sourceStillCurrent_());
            });
            switch (outcome) {
                case snapshots::Result::saved: notice(tx("已另存参数 · 不含音频")); break;
                case snapshots::Result::alreadyExists: notice(tx("文件已存在 · 未覆盖"),true); break;
                case snapshots::Result::invalidName: notice(tx("请选择新 .json 文件"),true); break;
                case snapshots::Result::stale: notice(tx("干声或草稿已变化 · 未保存"),true); break;
                case snapshots::Result::cancelled: notice(tx("已取消 · 未保存")); break;
                default: notice(tx("未保存 · 请检查目录权限"),true); break;
            }
        }
        updateButtons();
        if (save_.isEnabled()) save_.grabKeyboardFocus();
    }


    struct OpenPick { Target draft; String input; };
    bool canOpen() const {
        return isShowing() && available() && inOwnerReview() && !sourceLocked_ && !savePick_;
    }
    bool sameOpenContext(const OpenPick& pick) const {
        return canOpen() && pick.draft.revision==target_.revision &&
               pick.draft.params==target_.params && pick.input==input_.getText();
    }
    void cancelOpenPick() {
        openPick_.reset(); // Cancel late callbacks before dismissing the dialog.
        openChooser_.reset();
    }
    void cancelFilePicks() { cancelSavePick(); cancelOpenPick(); }
    void chooseOpen() {
        if (openPick_ || !canOpen() || !authorizeReviewAction(true)) return;
        try {
            openPick_=std::make_shared<const OpenPick>(OpenPick{target_,input_.getText()});
            openChooser_=std::make_unique<juce::FileChooser>(
                tx("打开参数文件 · 本地 JSON"),
                juce::File::getSpecialLocation(juce::File::userDocumentsDirectory),"*.json",false);
            updateButtons();
            openChooser_->launchAsync(juce::FileBrowserComponent::openMode |
                                     juce::FileBrowserComponent::canSelectFiles,
                [safe=SafePointer<SuggestionPanel>(this),pick=openPick_](const juce::FileChooser& dialog) {
                    if (!safe) return;
                    const auto selected=dialog.getResults();
                    const auto oneFile=selected.size()==1 ? selected[0] : juce::File{};
                    juce::MessageManager::callAsync([safe,pick,oneFile,number=selected.size()] {
                        if (safe) safe->finishOpen(pick,oneFile,number);
                    });
                });
        } catch (...) {
            cancelOpenPick();
            notice(tx("未打开 · 文件选择器不可用"),true);
            updateButtons();
        }
    }
    void finishOpen(const std::shared_ptr<const OpenPick>& pick,const juce::File& file,int number) {
        if (!pick || pick!=openPick_) return;
        cancelOpenPick();
        if (!isShowing()) return;
        if (number==0) {
            // Do not consume a previous draft ticket when the person cancels.
            notice(tx("已取消 · 草稿未修改"));
        } else {
            // A completed but invalid attempt must not leave an old proposal
            // armed under the new action. Keep the typed text and applied draft.
            clearPreview();
            if (number!=1 || file==juce::File()) {
                notice(tx("请选择一个本地 JSON 文件"),true);
            } else if (!sameOpenContext(*pick) || !authorizeReviewAction(true)) {
                notice(tx("干声或草稿已变化 · 未打开"),true);
            } else {
                files::Result found;
                try {
#if JUCE_WINDOWS
                    const std::filesystem::path path(file.getFullPathName().toWideCharPointer());
#else
                    const std::filesystem::path path(file.getFullPathName().toRawUTF8());
#endif
                    found=files::readChosen(path,target_,[this,&pick] {
                        return sameOpenContext(*pick) && (!sourceStillCurrent_ || sourceStillCurrent_());
                    });
                } catch (...) { /* do not log a pathname or the file contents */ }
                if (found.status==files::Status::loaded) {
                    input_.setText(String::fromUTF8(found.text.data(),static_cast<int>(found.text.size())),false);
                    count_.setText(String(static_cast<int>(input_.getText().getNumBytesAsUTF8()))+" / 4096 B",
                                   juce::dontSendNotification);
                    rejectedInsertion_=false;
                    rejectedText_.clear();
                    fileOpened_=true;
                    updateMode();
                    stageProposal(input_.getText(),true); // No confirmation or target mutation from opening a file.
                    return;
                }
                switch (found.status) {
                    case files::Status::tooLarge: notice(tx("超过 4096 字节 · 未打开"),true); break;
                    case files::Status::rejected: notice(describeFileProblem(found),true); break;
                    case files::Status::stale: notice(tx("干声或草稿已变化 · 未打开"),true); break;
                    case files::Status::unsafe: notice(tx("请选择普通本地 JSON · 不支持链接"),true); break;
                    default: notice(tx("文件不可读取 · 未打开"),true); break;
                }
            }
        }
        updateButtons();
        if (open_.isEnabled()) open_.grabKeyboardFocus();
    }

    void validate() {
        if (openPick_ || savePick_ || !authorizeReviewAction(true)) return;
        if (rejectedInsertion_) { notice(tx("请先替换过大的粘贴内容"),true); return; }
        stageProposal(input_.getText(),false);
    }
    void stageProposal(const String& text,bool fromFile) {
        const auto bytes=text.getNumBytesAsUTF8();
        if (bytes>4096) { clearPreview(); notice(describe(Error::tooLarge),true); updateButtons(); return; }
        const auto result=review_.stage(std::string_view(text.toRawUTF8(),bytes));
        preview_=result.preview;
        const bool unchanged=result.error==Error::noChange;
        noChangeRevision_=unchanged ? std::optional{target_.revision} : std::nullopt;
        reviewedText_=preview_ ? text : String{};
        showDiff();
        auto message=preview_ ? (fromFile ? tx("已打开 · 未应用") : tx("已校验 · 未应用"))
                              : fromFile && unchanged ? tx("已打开 · 与当前参数相同") : describe(result.error);
        const auto& problem=result.problem;
        const auto locate=!preview_ && !fromFile && problem.length && problem.offset<=bytes &&
                          problem.length<=bytes-problem.offset && text==input_.getText();
        if (locate) {
            // Reader offsets are UTF-8 bytes; the editor uses character indices.
            // Highlight unknown keys in place, never echo them in the status.
            const auto* raw=text.toRawUTF8();
            const auto start=String::fromUTF8(raw,static_cast<int>(problem.offset)).length();
            const auto count=String::fromUTF8(raw+problem.offset,static_cast<int>(problem.length)).length();
            input_.grabKeyboardFocus();
            input_.setHighlightedRegion({start,start+count});
            message=describeProblem(result.error,problem.parameter,problem.low,problem.high,problem.hint);
        }
        notice(message,!preview_ && result.error!=Error::noChange);
        showingProblem_=locate;
        updateButtons();
        if (preview_) {
            input_.setCaretPosition(0);
            table_.selectRow(0);
            table_.grabKeyboardFocus();
        }
    }
    void apply() {
        if (openPick_ || savePick_ || !authorizeReviewAction(true)) return;
        if (!preview_) return;
        if (input_.getText()!=reviewedText_) {
            clearPreview(); notice(tx("内容已变更，请重新校验"),true); updateButtons();
            return;
        }
        // Only the explicit enabled Apply button sends local confirmation.
        const auto result=review_.apply(preview_,localSuggestion::Consent::confirmedLocally);
        if (result==Error::ok) applied_=preview_;
        clearPreview();
        notice(result==Error::ok ? tx("已应用到离线草稿") : describe(result), result!=Error::ok);
        updateButtons();
        if (result==Error::ok) table_.grabKeyboardFocus();
    }
    void discardPreview() {
        if (!preview_ || openPick_ || savePick_ || !authorizeReviewAction(false)) return;
        // Cancel only this ticket. Keep the draft revision, comparison receipt,
        // undo authority and editable text. A later Apply requires fresh review.
        clearPreview();
        notice(applied_ ? tx("已放弃预览 · 保留已应用草稿") : tx("已放弃预览 · 未修改草稿"));
        updateButtons();
        focusPaste();
    }
    void undo() {
        if (preview_ || !applied_ || openPick_ || savePick_ || !authorizeReviewAction(false)) return;
        const auto result=review_.undo(applied_,localSuggestion::Consent::confirmedLocally);
        applied_.reset();
        clearPreview();
        notice(result==Error::ok ? (sourceLocked_ ? tx("已撤回 · 干声需重开") : tx("已撤回 · 已恢复原参数"))
                                 : describe(result),result!=Error::ok);
        updateButtons();
        focusPaste();
    }
    struct Row { String key, before, after; };
    void showDiff() {
        // Expire queued and copied callbacks for the preceding decision, even
        // when the user discarded it without advancing the draft revision.
        ++reviewGeneration_;
        const auto bind=[this](ReviewButton& button,void (SuggestionPanel::*action)()) {
            button.onClick=[safe=SafePointer<SuggestionPanel>(this),generation=reviewGeneration_,action] {
                if (safe && safe->isShowing() && safe->reviewGeneration_==generation)
                    (safe.getComponent()->*action)();
            };
        };
        bind(validate_,&SuggestionPanel::validate);
        bind(apply_,&SuggestionPanel::apply);
        bind(discard_,&SuggestionPanel::discardPreview);
        bind(undo_,&SuggestionPanel::undo);
        refreshRows();
    }
    void refreshRows() {
        rows_.clear();
        // A completed no-op review presents its own empty result. The
        // earlier applied ticket remains available exclusively to Save,
        // Copy and Undo; it is not a diff for the newly opened proposal.
        const auto ticket=preview_ ? preview_ : noChangeRevision_ ? Ticket{} : applied_;
        table_.getHeader().setColumnName(2,ticket && !preview_ ? tx("更改前") : tx("当前"));
        table_.getHeader().setColumnName(3,ticket && !preview_ ? tx("当前") : tx("建议"));
        if (ticket) {
            const Params& a=ticket->before;
            const Params& b=ticket->after;
            const auto v=[](double n,const char* unit,bool off) {
                if (off && n==0) return tx("关闭");
                auto s=String(n,6).trimCharactersAtEnd("0").trimCharactersAtEnd(".");
                return *unit ? s+" "+unit : s;
            };
            const auto add=[&](const String& key,double from,double to,const char* unit="",bool off=false) {
                if (from!=to)
                    rows_.push_back({key,v(from,unit,off),v(to,unit,off)});
            };
            add(tx("高通"),a.hpfHz,b.hpfHz,"Hz",true);
            for (size_t i=0;i<2;++i) {
                const auto eq=String("EQ ")+String(static_cast<int>(i+1));
                add(eq+tx(" 频率"),a.eq[i].hz,b.eq[i].hz,"Hz",true);
                add(eq+" Q",a.eq[i].q,b.eq[i].q);
                add(eq+tx(" 增益"),a.eq[i].db,b.eq[i].db,"dB");
            }
            add(tx("压缩阈值"),a.comp.thresholdDbfs,b.comp.thresholdDbfs,"dBFS");
            add(tx("压缩比"),a.comp.ratio,b.comp.ratio,":1");
            add(tx("压缩启动"),a.comp.attackMs,b.comp.attackMs,"ms");
            add(tx("压缩释放"),a.comp.releaseMs,b.comp.releaseMs,"ms");
            add(tx("去齿频率"),a.deEss.hz,b.deEss.hz,"Hz");
            add(tx("去齿衰减"),a.deEss.maxReductionDb,b.deEss.maxReductionDb,"dB");
        }
        const bool storedOnly=ticket && voxgleam::dsp::sameEffectiveSettings(ticket->before,ticket->after);
        resultLabel_.setText((noChangeRevision_ ? tx("无参数差异") :
                              storedOnly ? tx("仅存储值变化") : tx("参数差异"))+
                             (rows_.empty()?String{}:String("  ")+String(static_cast<int>(rows_.size()))),
                             juce::dontSendNotification);
        table_.deselectAllRows();
        table_.updateContent();
        if (!rows_.empty()) table_.scrollToEnsureRowIsOnscreen(0);
        repaint();
    }
    int getNumRows() override { return static_cast<int>(rows_.size()); }
    void paintRowBackground(juce::Graphics& g,int row,int,int,bool selected) override {
        g.fillAll(selected ? border : (row%2 ? strip : well));
    }
    void paintCell(juce::Graphics&,int,int,int,int,bool) override {}
    String getCellTooltip(int row,int column) override { return cell(row,column); }
    juce::Component* refreshComponentForCell(int row,int column,bool,juce::Component* previous) override {
        auto* label=static_cast<juce::Label*>(previous);
        if (!label) {
            label=new juce::Label();
            label->setInterceptsMouseClicks(false,false);
            label->setWantsKeyboardFocus(false);
            label->setBorderSize(juce::BorderSize<int>(0,7,0,7));
            label->setColour(juce::Label::textColourId,column==3?mint:paper);
            label->setFont(juce::Font(juce::FontOptions(13.f)));
            label->setJustificationType(column==1?juce::Justification::centredLeft:juce::Justification::centredRight);
        }
        label->setText(cell(row,column),juce::dontSendNotification);
        label->setTitle(getCellTooltip(row,column));
        return label;
    }
    String cell(int row,int col) const {
        if(row<0 || static_cast<size_t>(row)>=rows_.size()) return {};
        const auto& data=rows_[static_cast<size_t>(row)];
        return col==1?data.key:col==2?data.before:data.after;
    }

    Target& target_;
    localSuggestion::Review review_;
    Ticket preview_,applied_;
    std::optional<std::uint64_t> noChangeRevision_; // Presentation only; never Apply authority.
    String reviewedText_,rejectedText_;
    std::function<bool()> ownerAllows_,sourceStillCurrent_;
    bool showingProblem_{},wasLocked_{},rejectedInsertion_{},sourceLocked_{},featureCopyObserved_{},fileOpened_{};
    std::vector<Row> rows_;
    PasteEditor input_;
    juce::Label title_,mode_,inputLabel_,count_,resultLabel_,status_;
    std::uint64_t reviewGeneration_{};
    ReviewButton validate_{tx("校验")},apply_{tx("应用")},discard_{tx("放弃预览")},undo_{tx("撤回")};
    ActionButton save_{tx("另存参数")},open_{tx("打开参数文件")},copy_{tx("复制草稿")};
    std::shared_ptr<const snapshots::AcceptedDraft> savePick_;
    std::unique_ptr<juce::FileChooser> saveChooser_,openChooser_;
    std::shared_ptr<const OpenPick> openPick_;
    juce::TableListBox table_{"suggest-diff",this};
};
} // namespace desktop
