#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include <cstdint>
#include <functional>
#include <memory>
#include <utility>

namespace desktop {

// A preparation card, not a recorder, filesystem validator or recovery client.
// The existing recover_take.py guided flow alone validates the stopped stage,
// resolves the destination and asks for explicit EXPORT. In particular, neither
// having a plausible name nor being selected proves a path is safe or stopped.
class RecoveryHandoffPanel final : public juce::Component {
public:
    enum class Choice { stoppedStage, outputParent };
    using Chosen = std::function<void(juce::File)>;
    struct Actions {
        // Message thread only, like FileChooser. An empty File means cancel.
        std::function<void(Choice, Chosen)> choose;
        std::function<void(const juce::String&)> copy;
    };

    explicit RecoveryHandoffPanel(Actions actions = {}) : actions_(std::move(actions)) {
        setName(t("中断录音恢复交接"));
        setTitle(t("中断录音恢复交接"));
        setFocusContainerType(FocusContainerType::keyboardFocusContainer);
        addButton(stageButton_, "recovery.pickStage", t("选择中断目录"), [this] { pick(Choice::stoppedStage); });
        addButton(parentButton_, "recovery.pickOutputParent", t("选择目标父目录"), [this] { pick(Choice::outputParent); });
        addButton(commandButton_, "recovery.copyCommand", t("复制命令"), [this] { copy(command()); });
        addButton(stageCopy_, "recovery.copyStage", t("复制原目录"), [this] {
            if (ready() && stage_ != juce::File{}) copy(stage_.getFullPathName());
        });
        addButton(outputCopy_, "recovery.copyOutput", t("复制副本路径"), [this] {
            const auto output = outputPath();
            if (ready() && output != juce::File{}) copy(output.getFullPathName());
        });

        addEditor(stagePath_, "recovery.stagePath", t("原中断目录"), true);
        addEditor(outputPath_, "recovery.outputPath", t("新副本完整路径"), true);
        addEditor(outputName_, "recovery.outputName", t("副本目录名"), false);
        outputName_.setInputRestrictions(80);
        outputName_.setTextToShowWhenEmpty(t("新目录名（以 -recovered 结尾）"), juce::Colour(0xff98a1ac));
        outputName_.onTextChange = [this] { render(); };

#if JUCE_MAC
        stageButton_.setTooltip(t("选择保留 .voxgleam-take-… 原名的目录。按 ⌘⇧. 可在系统选择器显示隐藏项。"));
#else
        stageButton_.setTooltip(t("选择保留 .voxgleam-take-… 原名的目录。"));
#endif
        parentButton_.setTooltip(t("选择已存在的本地父目录，不要在选择器中创建目标目录。"));
        stageCopy_.setTooltip(t("原文粘贴到“中断目录路径”提示，不是命令参数。"));
        outputCopy_.setTooltip(t("原文粘贴到“新目标目录路径”提示，不是命令参数。"));
        commandButton_.setTooltip(t("只复制固定命令。在同版本源码根目录运行，需要 Python 3。"));

        instructions_.setComponentID("analysis.takeRecovery.instructions");
        instructions_.setName(t("中断录音恢复步骤"));
        instructions_.setReadOnly(true);
        instructions_.setMultiLine(true, true);
        instructions_.setScrollbarsShown(true);
        instructions_.setText(t("路径尚未校验。确认录音已停止，在同版本源码根目录运行（需 Python 3）：\n")
            + command() + t("\n分别把原目录和副本路径粘贴到终端提示，不要加到命令里。核对时长与音轨，输入 EXPORT 才另存；回车取消。"), false);
        addAndMakeVisible(instructions_);
        notice_.setComponentID("recovery.status");
        notice_.setName(t("恢复交接状态"));
        notice_.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(notice_);
        render();
    }

    ~RecoveryHandoffPanel() override { clearSelection(); }

    // The Workbench owner supplies the actual offline/interaction gate. It
    // must revoke on page exit or busy transition; no audio state is queried.
    void setHandoffActive(bool active) {
        if (active_ == active) return;
        active_ = active;
        if (!active_) clearSelection();
        render();
    }

    void focusFirst() {
        if (ready()) stageButton_.grabKeyboardFocus();
    }

    void visibilityChanged() override {
        if (!isShowing()) clearSelection();
        render();
    }

    void enablementChanged() override {
        if (!isEnabled()) clearSelection();
        render();
    }

    void resized() override {
        auto area = getLocalBounds();
        const auto row = [&] { return area.removeFromTop(29).reduced(0, 2); };
        stageButton_.setBounds(row());
        stagePath_.setBounds(row());
        parentButton_.setBounds(row());
        outputName_.setBounds(row());
        outputPath_.setBounds(row());
        auto copyRow = row();
        const auto copyWidth = copyRow.getWidth() / 3;
        commandButton_.setBounds(copyRow.removeFromLeft(copyWidth).reduced(1, 0));
        stageCopy_.setBounds(copyRow.removeFromLeft(copyWidth).reduced(1, 0));
        outputCopy_.setBounds(copyRow.reduced(1, 0));
        notice_.setBounds(area.removeFromTop(22));
        instructions_.setBounds(area);
    }

private:
    static juce::String t(const char* text) { return juce::String::fromUTF8(text); }

    void addButton(juce::TextButton& button, const char* id, juce::String label, std::function<void()> onClick) {
        button.setComponentID(id);
        button.setButtonText(label);
        button.setName(label);
        button.onClick = std::move(onClick);
        addAndMakeVisible(button);
    }

    void addEditor(juce::TextEditor& editor, const char* id, juce::String name, bool readOnly) {
        editor.setComponentID(id);
        editor.setName(name);
        editor.setMultiLine(false);
        editor.setReadOnly(readOnly);
        if (readOnly) editor.setTextToShowWhenEmpty(name, juce::Colour(0xff98a1ac));
        addAndMakeVisible(editor);
    }

    static juce::String command() {
#if JUCE_WINDOWS
        return "py -3 -B scripts/recording/recover_take.py guided";
#else
        return "python3 -B scripts/recording/recover_take.py guided";
#endif
    }

    // Port the original offline D6 panel's name check. This is only a UI
    // affordance matching the CLI's IDENTITY pattern, not duplicate IO policy.
    static bool stageNamePlausible(const juce::String& name) {
        const juce::String prefix(".voxgleam-take-");
        if (!name.startsWith(prefix)) return false;
        const auto tail = name.substring(prefix.length());
        const auto dash = tail.indexOfChar('-');
        const auto number = [](const juce::String& digits) {
            return digits.length() >= 1 && digits.length() <= 20 &&
                digits.containsOnly("0123456789") && (digits.length()==1 || !digits.startsWithChar('0'));
        };
        return dash >= 0 && number(tail.substring(0,dash)) && number(tail.substring(dash+1));
    }

    static bool usablePromptPath(const juce::File& path) {
        if (path == juce::File{}) return false;
        const auto value = path.getFullPathName();
        if (!juce::File::isAbsolutePath(value) || value.startsWith("//") || value.startsWithChar('\\')) return false;
        for (auto p = value.getCharPointer(); !p.isEmpty();) {
            const auto ch = p.getAndAdvance();
            // Plain prompt input only: reject terminal controls and characters
            // that can create a visually different line or direction.
            if (ch < 32 || (ch >= 127 && ch <= 159) || (ch >= 0x2028 && ch <= 0x202e)
                || (ch >= 0x2066 && ch <= 0x2069)) return false;
        }
#if JUCE_WINDOWS
        if (value.length() < 3 || value[1] != ':' || value[2] != '\\' ||
            !juce::String::charToString(value[0]).containsOnly("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ")) return false;
        const auto parts = juce::StringArray::fromTokens(value.substring(3), "\\/", "");
        for (const auto& part : parts)
            if (part.endsWithChar(' ') || part.endsWithChar('.') || part.containsChar(':')) return false;
#endif
        return true;
    }

    static juce::String pathKey(const juce::File& file) {
        auto name = file.getFullPathName();
#if JUCE_WINDOWS
        name = name.replaceCharacter('\\','/');
#endif
        // Conservative on case-sensitive filesystems, too. The CLI must
        // independently check names, links, parent identity and existence.
        return name.toLowerCase().trimCharactersAtEnd("/");
    }

    static bool atOrBelow(const juce::File& possibleChild, const juce::File& ancestor) {
        const auto child = pathKey(possibleChild);
        const auto parent = pathKey(ancestor);
        return child == parent || child.startsWith(parent + "/");
    }

    juce::File outputPath() const {
        if (stage_ == juce::File{} || parent_ == juce::File{}) return {};
        const auto name = outputName_.getText();
        if (!name.endsWith("-recovered") || name.length() <= 10 ||
            !name.containsOnly("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_")) return {};
        const auto output = parent_.getChildFile(name);
        return atOrBelow(output,stage_) || atOrBelow(stage_,output) ? juce::File{} : output;
    }

    bool ready() const { return active_ && isShowing() && isEnabled() && !selecting_; }

    void clearSelection() {
        ++generation_; // Clear before dropping the chooser; it may have queued a callback.
        selecting_ = false;
        chooser_.reset();
        stage_ = juce::File{};
        parent_ = juce::File{};
        outputName_.setText({}, false);
        error_.clear();
    }

    void pick(Choice kind) {
        if (!ready() || (kind == Choice::outputParent && stage_ == juce::File{})) return;
        if (kind == Choice::stoppedStage) {
            stage_ = juce::File{};
            outputName_.setText({}, false);
        }
        parent_ = juce::File{};
        error_.clear();
        const auto generation = ++generation_;
        selecting_ = true;
        render();
        auto done = [safe = juce::Component::SafePointer<RecoveryHandoffPanel>(this), generation, kind](juce::File file) {
            if (safe) safe->selected(generation,kind,file);
        };
        if (actions_.choose) {
            actions_.choose(kind,std::move(done));
            return;
        }
        chooser_ = std::make_unique<juce::FileChooser>(
            kind == Choice::stoppedStage ? t("选择已停止的 .voxgleam-take-… 目录") : t("选择副本的父目录"));
        chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
            [done = std::move(done)](const juce::FileChooser& picker) {
                const auto result = picker.getResult();
                juce::MessageManager::callAsync([done,result] { done(result); });
            });
    }

    void selected(std::uint64_t generation, Choice kind, const juce::File& file) {
        if (generation != generation_ || !selecting_) return;
        selecting_ = false;
        chooser_.reset();
        if (!ready() || file == juce::File{}) {
            render();
            return;
        }
        if (!usablePromptPath(file)) {
            error_ = t("此路径不适合终端交接");
        } else if (kind == Choice::stoppedStage) {
            if (stageNamePlausible(file.getFileName())) {
                stage_ = file;
                outputName_.setText("take-" + file.getFileName().substring(juce::String(".voxgleam-take-").length()) + "-recovered", false);
            } else {
                error_ = t("请选择原名的中断目录");
            }
        } else if (stage_ == juce::File{} || atOrBelow(file,stage_)) {
            error_ = t("目标不能位于原录音内");
        } else {
            parent_ = file;
        }
        render();
    }

    void copy(const juce::String& value) {
        if (!ready() || value.isEmpty()) return;
        if (actions_.copy) actions_.copy(value);
        else juce::SystemClipboard::copyTextToClipboard(value);
    }

    void render() {
        const bool on = ready();
        const bool hasStage = stage_ != juce::File{};
        const auto output = outputPath();
        const bool hasOutput = output != juce::File{};
        stageButton_.setEnabled(on);
        parentButton_.setEnabled(on && hasStage);
        commandButton_.setEnabled(on);
        stageCopy_.setEnabled(on && hasStage);
        outputCopy_.setEnabled(on && hasOutput);
        outputName_.setEnabled(on && hasStage);
        stagePath_.setText(hasStage ? stage_.getFullPathName() : juce::String{}, false);
        outputPath_.setText(hasOutput ? output.getFullPathName() : juce::String{}, false);
        stagePath_.setTooltip(stagePath_.getText());
        outputPath_.setTooltip(outputPath_.getText());
        notice_.setText(selecting_ ? t("正在选择") : error_.isNotEmpty() ? error_
            : parent_ != juce::File{} && !hasOutput ? t("请改用有效且不重叠的副本名")
            : t("尚未校验 · 未创建副本"), juce::dontSendNotification);
    }

    Actions actions_;
    juce::File stage_, parent_;
    juce::String error_;
    std::unique_ptr<juce::FileChooser> chooser_;
    std::uint64_t generation_{};
    bool active_{}, selecting_{};
    juce::TextButton stageButton_, parentButton_, commandButton_, stageCopy_, outputCopy_;
    juce::TextEditor stagePath_, outputName_, outputPath_, instructions_;
    juce::Label notice_;
};

} // namespace desktop
