#include "output.hpp"
#include "anonymous_listen.hpp"
#if JUCE_WINDOWS
#include "analysis_exit_protection.hpp"
#endif
#if defined(VOXGLEAM_ENABLE_DESKTOP_STARTUP_GUARD) && VOXGLEAM_ENABLE_DESKTOP_STARTUP_GUARD
#include "startup_guard_entry.hpp"
#endif
#include "scene_workspace.hpp"
#include "direction_picker_workspace.hpp"
#include "mac_rack_workspace.hpp"
#include "win_rack_workspace.hpp"
#if JUCE_MAC && defined(VOXGLEAM_BUILD_MAC_RAW_CAPTURE_APP) && VOXGLEAM_BUILD_MAC_RAW_CAPTURE_APP
#include "mac_raw_capture_workspace.hpp"
#define VG_MAC_RAW_CAPTURE_APP 1
#else
#define VG_MAC_RAW_CAPTURE_APP 0
#endif
#if JUCE_MAC && defined(VOXGLEAM_BUILD_MAC_RACK_CAPTURE_APP) && VOXGLEAM_BUILD_MAC_RACK_CAPTURE_APP
#include "mac_rack_capture_workspace.hpp"
#define VG_MAC_RACK_CAPTURE_APP 1
#else
#define VG_MAC_RACK_CAPTURE_APP 0
#endif
#if VG_MAC_RACK_CAPTURE_APP && defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE
#define VG_MAC_PRINTED_VOCAL_APP 1
#else
#define VG_MAC_PRINTED_VOCAL_APP 0
#endif
#define VG_MAC_CAPTURE_WORKSPACE (VG_MAC_RAW_CAPTURE_APP || VG_MAC_RACK_CAPTURE_APP)
#if VG_MAC_CAPTURE_WORKSPACE || VOXGLEAM_ENABLE_DIRECTION_DEVICE_PICKER || (defined(__APPLE__) && VOXGLEAM_ENABLE_MAC_DEVICE_WORKSPACE) || (defined(_WIN32) && VOXGLEAM_ENABLE_WINDOWS_DEVICE_WORKSPACE)
#define VOXGLEAM_HAS_DEVICE_WORKSPACE 1
#else
#define VOXGLEAM_HAS_DEVICE_WORKSPACE 0
#endif
#if JUCE_MAC && defined(VOXGLEAM_ENABLE_MAC_TIMELINE_PROJECT_PILOT) && VOXGLEAM_ENABLE_MAC_TIMELINE_PROJECT_PILOT
#include "mac_timeline_project_bootstrap.hpp"
#include "timeline_project_entry_dialog.hpp"
#define VG_MAC_TIMELINE_ENTRY 1
#else
#define VG_MAC_TIMELINE_ENTRY 0
#endif
#include "project.hpp"
#include "suggestion_panel.hpp"
#include "recovery_handoff_panel.hpp"
#include "trial_feature_panel.hpp"
#include "core/playback/audition_focus.hpp"
#include "core/use_case/suggestion_draft.hpp"
#include "core/use_case/export_choice.hpp"
#include "core/use_case/publish.hpp"
#if defined(VOXGLEAM_PROJECT_OPEN_FIXTURE) && defined(VOXGLEAM_SYNTHETIC_MAC_ANALYSIS)
#define VG_MAC_ANALYSIS 1 // test TU supplies a synthetic output, never a native unit
#elif JUCE_MAC && defined(VOXGLEAM_ENABLE_MAC_ANALYSIS_OUTPUT) && VOXGLEAM_ENABLE_MAC_ANALYSIS_OUTPUT
#include "mac_analysis_output.hpp"
#define VG_MAC_ANALYSIS 1
#else
#define VG_MAC_ANALYSIS 0
#endif
#include <cstdio>
#include <cstring>
#include <functional>
#include <limits>
#include <new>
#include <thread>
#include <iostream>

namespace desktop {
#if VG_MAC_TIMELINE_ENTRY
namespace timelineBoot=voxgleam::desktop::mac_timeline_project_bootstrap;
namespace timelineEntry=voxgleam::desktop::timeline_project_entry;
#endif
const auto bg = Colour::fromRGB(15, 25, 28);
const auto face = Colour::fromRGB(23, 36, 40);
const auto graph = Colour::fromRGB(12, 22, 25);
const auto line = Colour::fromRGB(53, 72, 75);
const auto fg = Colour::fromRGB(225, 236, 231);
const auto muted = Colour::fromRGB(155, 176, 174);
const auto mint = Colour::fromRGB(177, 246, 161);
const auto amber = Colour::fromRGB(247, 199, 116);

class Theme : public LookAndFeel_V4 {
public:
    Theme() {
        setColour(ResizableWindow::backgroundColourId, bg);
        setColour(TextButton::buttonColourId, face);
        setColour(TextButton::buttonOnColourId, mint);
        setColour(TextButton::textColourOffId, fg);
        setColour(TextButton::textColourOnId, graph);
        setColour(ComboBox::backgroundColourId, face);
        setColour(ComboBox::outlineColourId, line);
        setColour(ComboBox::textColourId, fg);
        setColour(Label::textColourId, fg);
        setColour(PopupMenu::backgroundColourId, face);
        setColour(PopupMenu::textColourId, fg);
        setColour(PopupMenu::highlightedBackgroundColourId, line);
    }
    Font getTextButtonFont(TextButton&, int) override { return Font(FontOptions(13.8f)); }
    void drawButtonBackground(Graphics& g, Button& b, const Colour&, bool over, bool down) override {
        const auto area = b.getLocalBounds().toFloat().reduced(0.5f);
        const bool active = b.getToggleState() || b.getProperties().getWithDefault("primary", false);
        auto col = active ? mint : face;
        if (down) col = col.darker(.18f);
        else if(over) col = col.brighter(.12f);
        g.setColour(col.withMultipliedAlpha(b.isEnabled() ? 1.f : .42f));
        g.fillRoundedRectangle(area, 5.f);
        g.setColour((active ? mint : line).withMultipliedAlpha(b.isEnabled() ? 1.f : .5f));
        g.drawRoundedRectangle(area, 5.f, 1.f);
    }
};

class Wave final : public Component {
public:
    const Source* source{};
    uint64_t a{}, b{};
    double cursor{-1};
    bool locked{};
    int channel{};
    Wave() { setWantsKeyboardFocus(true); }
    std::function<void(uint64_t,uint64_t)> choose;
    std::function<void()> startSelection;
    std::function<void(uint64_t)> seek;
    void paint(Graphics& g) override {
        const auto r = graphBounds();
        g.fillAll(graph);
        g.setColour(line);
        g.drawRect(getLocalBounds(), 1);
        g.drawHorizontalLine(r.getY(), 0.f, static_cast<float>(getWidth()));
        g.drawHorizontalLine(r.getBottom(), 0.f, static_cast<float>(getWidth()));
        if (!source) {
            g.setColour(fg);
            g.setFont(17.f);
            g.drawText(tr("拖入 WAV 或工程"), r.reduced(12), Justification::centred);
            return;
        }
        if (channel < 0) {
            g.setColour(fg); g.setFont(16.f);
            g.drawText(tr("立体声 WAV：先在左侧明确选择左或右声道"), r.reduced(12), Justification::centred);
            return;
        }
        g.setFont(12.f);
        const auto& peaks = source->peaks[static_cast<size_t>(channel)];
        const auto total = source->info.totalFrames;
        const auto duration = static_cast<double>(total) / source->info.sampleRate;
        for (int i = 0; i <= 8; ++i) {
            const float fraction = i / 8.f;
            const float x = static_cast<float>(r.getX()) + r.getWidth() * fraction;
            g.setColour(line.withAlpha(.42f));
            g.drawVerticalLine(static_cast<int>(x), static_cast<float>(r.getY()), static_cast<float>(r.getBottom()));
            if (i < 8) {
                g.setColour(muted);
                g.drawText(timeAt(duration * fraction).upToFirstOccurrenceOf(".", false, false),
                           static_cast<int>(x) + 3, 3, 50, 17, Justification::centredLeft);
            }
        }
        if (total == 0) return;
        const auto [first,last] = displayedRange();
        const auto left = pixelAt(first);
        const auto right = pixelAt(last);
        g.setColour(mint.withAlpha(.12f));
        g.fillRect(left, static_cast<float>(r.getY()), right - left, static_cast<float>(r.getHeight()));
        g.setColour(line.withAlpha(.7f));
        g.drawHorizontalLine(r.getCentreY(), static_cast<float>(r.getX()), static_cast<float>(r.getRight()));
        g.setColour(mint.withAlpha(.93f));
        for (int px = 0; px < r.getWidth(); ++px) {
            const auto idx = static_cast<size_t>(px) * peaks.size() / static_cast<size_t>(r.getWidth());
            const auto mag = peaks[idx] * r.getHeight() * .47f;
            g.drawVerticalLine(r.getX() + px, r.getCentreY() - mag, r.getCentreY() + mag + .5f);
        }
        g.setColour(mint.withAlpha(.82f));
        for (auto x : {left, right}) {
            g.drawVerticalLine(static_cast<int>(x), static_cast<float>(r.getY()), static_cast<float>(r.getBottom()));
            g.fillRoundedRectangle(x - 2.5f, static_cast<float>(r.getBottom()) - 9.f, 5.f, 9.f, 2.f);
        }
        if (cursor >= 0 && cursor <= 1) {
            const auto x = static_cast<float>(r.getX() + cursor * r.getWidth());
            g.setColour(mint);
            g.drawVerticalLine(static_cast<int>(x), 20.f, static_cast<float>(r.getBottom()));
            Path pointer; pointer.addTriangle(x - 5.f, 20.f, x + 5.f, 20.f, x, 28.f);
            g.fillPath(pointer);
        }
        g.setColour(muted);
        const auto caption = dragging
            ? timeAt(static_cast<double>(first)/source->info.sampleRate) + "  –  " +
              timeAt(static_cast<double>(last)/source->info.sampleRate) + "   " +
              String(static_cast<double>(last-first)/source->info.sampleRate,2) + tr(" 秒") +
              (last-first == limit() ? tr("（已达上限）") : String())
            : tr("拖边调整 · 框内移动 · Shift 拖选 · 点击定位 · 最长 ")+String(api::maxSelectionSeconds)+tr(" 秒");
        g.drawText(caption, r.getX() + 7, r.getBottom() + 3, r.getWidth() - 12, 20, Justification::centredLeft);
    }
    using Range = std::pair<uint64_t,uint64_t>;
    Range displayedRange() const { return dragging ? preview : Range{a,b}; }
    void cancelDrag() {
        mode=Mode::none;
        dragging=false;
        repaint();
    }
    void focusLost(FocusChangeType) override { cancelDrag(); }
    void visibilityChanged() override { if (!isVisible()) cancelDrag(); }
    bool keyPressed(const KeyPress& key) override {
        if (key!=KeyPress::escapeKey || mode==Mode::none) return false;
        cancelDrag();
        return true;
    }
    void mouseMove(const MouseEvent& e) override {
        const auto hit=hitTestAt(e);
        setMouseCursor(hit==Mode::left || hit==Mode::right ? MouseCursor::LeftRightResizeCursor :
                       hit==Mode::move ? MouseCursor::DraggingHandCursor :
                       hit==Mode::create ? MouseCursor::CrosshairCursor : MouseCursor::NormalCursor);
    }
    void mouseDown(const MouseEvent& e) override {
        cancelDrag();
        const auto hit=hitTestAt(e);
        if (hit==Mode::none) return;
        if (startSelection) startSelection();
        if (isShowing()) grabKeyboardFocus();
        mode=hit;
        downX=e.x;
        anchor=frameAt(e.x);
    }
    void mouseDrag(const MouseEvent& e) override { track(e.x); }
    void mouseUp(const MouseEvent& e) override {
        // The last drag event may precede the actual release position.
        track(e.x);
        if (mode==Mode::none) return;
        const auto [first,last]=displayedRange();
        const bool commit=dragging;
        cancelDrag();
        if (commit) {
            if ((first!=a || last!=b) && choose) choose(first,last);
        } else if (seek) seek(anchor);
    }
private:
    enum class Mode { none,create,left,right,move };
    juce::Rectangle<int> graphBounds() const { return getLocalBounds().reduced(8, 0).withTrimmedTop(27).withTrimmedBottom(26); }
    uint64_t limit() const { return uint64_t(source->info.sampleRate)*api::maxSelectionSeconds; }
    float pixelAt(uint64_t frame) const {
        const auto r=graphBounds();
        return static_cast<float>(r.getX()+r.getWidth()*static_cast<double>(frame)/source->info.totalFrames);
    }
    uint64_t frameAt(int x) const {
        const auto r=graphBounds();
        const auto width=static_cast<uint64_t>(std::max(1,r.getWidth()));
        const auto px=static_cast<uint64_t>(jlimit(r.getX(),r.getRight(),x)-r.getX());
        return (source->info.totalFrames*px + width/2)/width;
    }
    uint64_t resizedFrame(uint64_t edge, int x) const {
        const auto r=graphBounds();
        const auto total=source->info.totalFrames;
        const auto delta=static_cast<int64_t>(x)-downX;
        if (delta<0 && x<=r.getX()) return 0;
        if (delta>0 && x>=r.getRight()) return total;
        const auto width=static_cast<uint64_t>(std::max(1,r.getWidth()));
        // The entire handle margin can be grabbed. Shift the exact endpoint
        // by the drag distance so off-centre grabs don't jump to the cursor.
        const auto pixels=std::min<uint64_t>(static_cast<uint64_t>(std::abs(delta)),width);
        const auto frames=(total*pixels+width/2)/width;
        return delta<0 ? edge-std::min(edge,frames) : edge+std::min(total-edge,frames);
    }
    Mode hitTestAt(const MouseEvent& e) const {
        if (!source || locked || channel<0 || !source->info.totalFrames || graphBounds().isEmpty() ||
            !graphBounds().expanded(5,0).contains(e.getPosition())) return Mode::none;
        if (e.mods.isShiftDown()) return Mode::create;
        const auto left=std::abs(pixelAt(a)-e.x), right=std::abs(pixelAt(b)-e.x);
        if (std::min(left,right)<=5.f) return left<right ? Mode::left : Mode::right;
        const auto at=frameAt(e.x);
        return at>a && at<b && b-a<source->info.totalFrames ? Mode::move : Mode::create;
    }
    void track(int x) {
        if (mode==Mode::none) return;
        if (locked || !source) { cancelDrag(); return; }
        const bool resize=mode==Mode::left || mode==Mode::right;
        if (!dragging && std::abs(static_cast<int64_t>(x)-downX)<(resize ? 1 : 3)) return;
        dragging=true;
        const uint64_t total=source->info.totalFrames;
        const uint64_t minLength=std::min<uint64_t>(source->info.sampleRate/2,total);
        const uint64_t maxLength=std::min(limit(),total);
        const auto at=resize ? resizedFrame(mode==Mode::left ? a : b,x) : frameAt(x);
        // Same half-open frame range for live paint and commit. Never round
        // the stationary edge (or a moved selection's length) through pixels.
        if (mode==Mode::move) {
            const auto first=at>=anchor ? a+std::min(at-anchor,total-b) : a-std::min(anchor-at,a);
            preview={first,first+(b-a)};
        } else if (resize && x==downX) {
            preview={a,b};
        } else if (mode==Mode::left || (mode==Mode::create && at<anchor)) {
            const auto last=std::max(mode==Mode::left ? b : anchor,minLength);
            preview={std::clamp(at,last-std::min(last,maxLength),last-minLength),last};
        } else {
            const auto first=std::min(mode==Mode::right ? a : anchor,total-minLength);
            preview={first,std::clamp(at,first+minLength,std::min(first+maxLength,total))};
        }
        repaint();
    }
    Mode mode{Mode::none};
    bool dragging{};
    int downX{};
    uint64_t anchor{};
    Range preview{};
};


namespace draftUI {
using Draft = api::SuggestionDraft;
using Transport = Draft::Transport;

// Owns only an approved offline destination and a draft worker. This view has
// no Output/ClipSet, audio device API, audio callback, blind vote or export.
class Pane final : public Component, private Timer {
public:
    Pane(Draft::Selection selection, std::uint64_t ownerEpoch, trial::Aim aim,
         const String& section, std::function<bool()> current, bool smoke=false)
        : draft_(selection),
          trialSelection_{std::move(selection.input),selection.sourceRevision,selection.range,selection.channel,ownerEpoch},
          trialAim_(aim), panel_(draft_.editor()), current_(std::move(current)), smoke_(smoke) {
        addAndMakeVisible(panel_);
        for (auto* tab : {&pasteTab_,&trialTab_}) {
            addAndMakeVisible(*tab);
            tab->setRadioGroupId(0xD7);
            tab->setColour(TextButton::buttonColourId,face);
            tab->setColour(TextButton::buttonOnColourId,mint);
            tab->setColour(TextButton::textColourOffId,fg);
            tab->setColour(TextButton::textColourOnId,graph);
        }
        pasteTab_.setToggleState(true,dontSendNotification);
        pasteTab_.onClick=[this]{ showTrial(false); };
        trialTab_.onClick=[this]{ showTrial(true); };
        addAndMakeVisible(section_);
        addAndMakeVisible(render_);
        addAndMakeVisible(reveal_);
        addAndMakeVisible(note_);
        section_.setText(section,dontSendNotification);
        section_.setMinimumHorizontalScale(.74f);
        for (auto* caption:{&section_,&note_}) caption->setColour(Label::textColourId,muted);
        note_.setMinimumHorizontalScale(.74f);
        note_.setText(tr("仅使用已应用草稿 · 不播放"),dontSendNotification);
        render_.onClick=[this]{ chooseFolder(); };
        render_.setTitle(tr("生成已应用草稿的等响 WAV"));
        reveal_.onClick=[this]{ revealFolder(); };
        reveal_.setEnabled(false);

        // This Workbench exposes no in-app recording or streaming transport:
        // RackPanel only inventories endpoints and can never arm; the current
        // authorizing policy comes from Workbench::draftContext, not device
        // labels or the user's paste. Replace this with actual synchronized
        // transport observations before introducing live capture/streaming.
        if (context()) draft_.updateTransport(Transport::stopped,Transport::stopped);
        panel_.bindReviewGuards([this] { return manualReviewContext(); },
                                [this] { return sourceStillCurrent(); });
        panel_.refreshTarget();
        updateButtons();
        setSize(764,466);
        startTimerHz(12);
    }
    ~Pane() override {
        retire();
        if (worker_.joinable()) worker_.join();
    }
    void retire() {
        if (!active_) return;
        active_=false;
        stopTimer();
        worker_.request_stop();
        draft_.cancelAudition();
        draft_.updateTransport(Transport::unknown,Transport::unknown);
        chooser_.reset();
        revokeOfflineReview();
        panel_.clearPaste();
#if VOXGLEAM_DESKTOP_SMOKE
        if (smoke_) std::cerr<<"DRAFT_DISABLED"<<std::endl;
#endif
    }
    void revokeTrial() {
        if (trialPanel_) trialPanel_->invalidateSelection(true);
    }
    void revokeOfflineReview() {
        revokeTrial();
        panel_.revokeReviewContext();
    }
    void focusPage() {
        if (trialVisible_ && trialPanel_) {
            if (!trialPanel_->focusMeasure()) trialTab_.grabKeyboardFocus();
        } else panel_.focusPaste();
    }
    void resized() override {
        auto bounds=getLocalBounds();
        auto bar=bounds.removeFromTop(43).reduced(10,6);
        pasteTab_.setBounds(bar.removeFromLeft(82));
        bar.removeFromLeft(5);
        trialTab_.setBounds(bar.removeFromLeft(82));
        bar.removeFromLeft(8);
        if (!trialVisible_) {
            reveal_.setBounds(bar.removeFromRight(106));
            bar.removeFromRight(6);
            render_.setBounds(bar.removeFromRight(106));
        }
        section_.setBounds(bar.reduced(3,0));
        note_.setBounds(bounds.removeFromBottom(30).reduced(12,1));
        panel_.setBounds(bounds);
        if (trialPanel_) trialPanel_->setBounds(bounds);
    }
    void paint(Graphics& g) override {
        g.fillAll(face);
        g.setColour(line);
        g.drawHorizontalLine(42,0.f,static_cast<float>(getWidth()));
        g.drawHorizontalLine(getHeight()-30,0.f,static_cast<float>(getWidth()));
    }
private:
#if defined(VOXGLEAM_PROJECT_OPEN_FIXTURE)
    friend struct DraftComparisonFixture;
#endif
    bool context() const { return active_ && current_ && current_(); }
    bool appliedComparisonContext() const {
        return context() && !trialVisible_ && !panel_.hasUnappliedPreview();
    }
    bool manualReviewContext() const { return context() && !trialVisible_ && !busy_ && !chooser_; }
    bool sourceStillCurrent() const noexcept {
        // Read only inspected file metadata on explicit Validate/Apply;
        // never fetch a pathname from the pasted suggestion or clipboard.
        try {
            const auto now=api::detail::metadata(trialSelection_.source);
            return now.fileBytes==trialSelection_.revision.fileBytes &&
                   now.lastWrite==trialSelection_.revision.lastWrite;
        } catch(...) { return false; }
    }
    void noteTrialCopy(std::uint64_t epoch) {
        // An event for this owner window only. It says nothing about how
        // any externally authored reply was made or which model made it.
        const auto current=currentTrial();
        if (current && current->ownerEpoch==epoch) panel_.setFeatureCopyObserved(true);
    }

    // Same inspected WAV/range/channel as the draft, never a pathname from
    // pasted data. The owner callback must still warrant the offline view.
    std::optional<trial::Selection> currentTrial() const {
        const auto& target=draft_.editor();
        if (!trialVisible_ || !context() || busy_ || chooser_ ||
            target.recording!=Transport::stopped || target.streaming!=Transport::stopped) return {};
        return trialSelection_;
    }
    void showTrial(bool next) {
        if (next==trialVisible_ || !context() || chooser_) return;
        trialVisible_=next;
        if (next && !trialPanel_) {
            trialPanel_=std::make_unique<TrialFeaturePanel>(
                [this] { return currentTrial(); }, [this] { return trialAim_; },
                [this](std::uint64_t epoch) { noteTrialCopy(epoch); });
            addChildComponent(*trialPanel_);
        }
        pasteTab_.setToggleState(!next,dontSendNotification);
        trialTab_.setToggleState(next,dontSendNotification);
        panel_.setVisible(!next);
        if (trialPanel_) {
            trialPanel_->setVisible(next);
            revokeTrial();
        }
        render_.setVisible(!next);
        reveal_.setVisible(!next);
        updateButtons();
        resized();
        focusPage();
    }
    void timerCallback() override {
        if (!context()) {
            revokeOfflineReview();
            worker_.request_stop();
            draft_.cancelAudition();
            draft_.updateTransport(Transport::unknown,Transport::unknown);
            panel_.refreshTarget();
        }
        if (receipt_ && receipt_->revision()!=draft_.editor().revision) {
            receipt_.reset();
            note_.setText(tr("草稿已修改，请重新生成对比"),dontSendNotification);
        }
        updateButtons();
    }
    void updateButtons() {
        const auto allowed=appliedComparisonContext();
        const auto waiting=panel_.hasUnappliedPreview();
        const auto& editor=draft_.editor();
        const bool compare=draft_.hasProcessingAgainstDry();
        const bool storedOnly=!compare && editor.params!=voxgleam::dsp::Params{};
        render_.setButtonText(waiting ? tr("先确认建议") : storedOnly ? tr("与原声处理相同") : tr("对比已应用草稿"));
        const bool stopped=editor.recording==Transport::stopped && editor.streaming==Transport::stopped;
        render_.setEnabled(allowed && stopped && !busy_ && !chooser_ && compare);
        reveal_.setEnabled(allowed && stopped && !busy_ && receipt_ &&
                           receipt_->revision()==editor.revision);
        panel_.refreshActions();
    }
    void chooseFolder() {
        if (!render_.isEnabled() || busy_ || chooser_ || !appliedComparisonContext()) return;
        const auto shownRevision=draft_.editor().revision;
        chooser_=std::make_unique<FileChooser>(tr("选择本地对比保存位置"), File(), String{});
        updateButtons();
        chooser_->launchAsync(FileBrowserComponent::openMode | FileBrowserComponent::canSelectDirectories,
            [safe=SafePointer<Pane>(this),shownRevision](const FileChooser& dialog) {
                if (!safe) return;
                const auto directory=dialog.getResult();
                MessageManager::callAsync([safe,shownRevision,directory] {
                    if (!safe) return;
                    safe->chooser_.reset();
                    if (directory != File() && safe->appliedComparisonContext() &&
                        safe->draft_.editor().revision==shownRevision)
                        safe->render(directory);
                    else safe->updateButtons();
                });
            });
    }
    void render(const File& directory) {
        if (busy_ || !appliedComparisonContext() || !directory.isDirectory()) { updateButtons(); return; }
        if (worker_.joinable()) worker_.join();
        const auto target=directory.getNonexistentChildFile("VoxGleam-Draft-A-B",{},false);
        auto job=draft_.authorize(nativePath(target),Draft::Consent::confirmedLocally);
        if (!job) { updateButtons(); return; }
        busy_=true;
        receipt_.reset();
        note_.setText(tr("正在生成等响对比…"),dontSendNotification);
        updateButtons();
#if VOXGLEAM_DESKTOP_SMOKE
        if (smoke_) std::cerr<<"DRAFT_RENDER_REQUEST"<<std::endl;
#endif
        worker_=std::jthread([safe=SafePointer<Pane>(this),request=std::move(*job)](std::stop_token stop) mutable {
            std::shared_ptr<Draft::Prepared> prepared;
            try { prepared=std::make_shared<Draft::Prepared>(Draft::prepare(std::move(request),stop)); }
            catch(...) { /* let the UI report the failed work if still relevant */ }
            MessageManager::callAsync([safe,prepared,stop] {
#if VOXGLEAM_DESKTOP_SMOKE
                if (safe && safe->smoke_) {
                    std::cerr<<"DRAFT_STAGED"<<std::endl;
                    if (++safe->proofResults_==2) {
                        Timer::callAfterDelay(4200,[safe,prepared,stop] {
                            if (safe) safe->finish(prepared,stop);
                        });
                        return;
                    }
                }
#endif
                if (safe) safe->finish(prepared,stop);
            });
        });
    }
    void finish(const std::shared_ptr<Draft::Prepared>& prepared,std::stop_token stop) {
        busy_=false;
        if (!context()) { draft_.cancelAudition(); return; }
        if (panel_.hasUnappliedPreview()) {
            draft_.cancelAudition();
            note_.setText(tr("未生成对比，请回到已应用草稿"),dontSendNotification);
            updateButtons();
            return;
        }
        auto result=prepared ? draft_.publish(std::move(*prepared),stop) : Draft::Result{};
        receipt_=std::move(result.receipt);
        if (receipt_) {
            note_.setText(tr("已生成：A 原声／B 草稿 · 未播放"),dontSendNotification);
        } else {
            const auto prefix=result.outcome.status==api::Status::unsuitable ? tr("没有可比差异") : tr("未生成");
            const auto reason=String::fromUTF8(result.outcome.message.c_str());
            note_.setText(reason.isEmpty() ? prefix : prefix+" · "+reason,dontSendNotification);
        }
#if VOXGLEAM_DESKTOP_SMOKE
        if (smoke_) std::cerr << (receipt_ ? "DRAFT_READY " : "DRAFT_REFUSED ")
                              << static_cast<int>(result.outcome.status) << " audio=0"<<std::endl;
#endif
        updateButtons();
    }
    void revealFolder() {
        if (!appliedComparisonContext()) { updateButtons(); return; }
        if (!reveal_.isEnabled() || !receipt_ || !draft_.isCurrent(*receipt_)) {
            receipt_.reset();
            note_.setText(tr("选区或草稿已变化，请重新生成"),dontSendNotification);
            updateButtons();
            return;
        }
        const auto directory=asFile(receipt_->path());
        if (!directory.isDirectory() || directory.isSymbolicLink()) {
            receipt_.reset();
            note_.setText(tr("对比目录不可用"),dontSendNotification);
            updateButtons();
            return;
        }
#if JUCE_WINDOWS || JUCE_MAC
        directory.revealToUser(); // Native Finder/Explorer directory, never a WAV.
#else
        // The generic JUCE Linux reveal launches an external opener. Keep
        // this app analysis-only and give the user the directory path instead.
        SystemClipboard::copyTextToClipboard(directory.getFullPathName());
        note_.setText(tr("已复制目录 · 未播放"),dontSendNotification);
 #if VOXGLEAM_DESKTOP_SMOKE
        if (smoke_ && SystemClipboard::getTextFromClipboard()==directory.getFullPathName())
            std::cerr<<"DRAFT_LOCATION_COPIED"<<std::endl;
 #endif
#endif
    }

    Draft draft_;
    const trial::Selection trialSelection_;
    const trial::Aim trialAim_;
    SuggestionPanel panel_;
    std::unique_ptr<TrialFeaturePanel> trialPanel_;
    std::function<bool()> current_;
    const bool smoke_;
#if VOXGLEAM_DESKTOP_SMOKE
    unsigned proofResults_{};
#endif
    Label section_,note_;
    TextButton pasteTab_{tr("粘贴建议")},trialTab_{tr("试音特征")};
    TextButton render_{tr("对比已应用草稿")};
#if JUCE_WINDOWS || JUCE_MAC
    TextButton reveal_{tr("打开位置")};
#else
    TextButton reveal_{tr("复制位置")};
#endif
    std::unique_ptr<FileChooser> chooser_;
    std::optional<Draft::Receipt> receipt_;
    std::jthread worker_;
    bool active_{true},busy_{},trialVisible_{};
};

class Window final : public DocumentWindow {
public:
    Window(Draft::Selection selection,std::uint64_t ownerEpoch,trial::Aim aim,
           const String& section,std::function<bool()> current,bool smoke)
        : DocumentWindow(tr("VoxGleam · 离线建议"),bg,DocumentWindow::closeButton) {
        setUsingNativeTitleBar(false);
        setResizable(true,false);
        setResizeLimits(520,430,1050,850);
        setContentOwned(new Pane(std::move(selection),ownerEpoch,aim,section,std::move(current),smoke),true);
        centreWithSize(764,488);
    }
    void activate() {
        setVisible(true);
        toFront(true);
        static_cast<Pane*>(getContentComponent())->focusPage();
    }
    void revokeOfflineReview() { static_cast<Pane*>(getContentComponent())->revokeOfflineReview(); }
    void closeButtonPressed() override {
        static_cast<Pane*>(getContentComponent())->retire();
        setVisible(false);
    }
};
} // namespace draftUI

namespace demo {
namespace dd=api::detail;
constexpr unsigned rate=48000, frames=12*rate, half=rate/2;
constexpr char fileName[]="Synthetic-Demo.wav";
static_assert(frames*2+44<2*1024*1024);

int tone(std::uint32_t phase) noexcept {
    // Fixed integer lookup and interpolation: no platform math/random state
    // influences the PCM bytes. The 12-second material is not a human voice.
    constexpr std::array<int,65> quarter{
        0,804,1608,2410,3212,4011,4808,5602,6393,7179,7962,8739,9512,
        10278,11039,11793,12539,13279,14010,14732,15446,16151,16846,17530,18204,18868,
        19519,20159,20787,21403,22005,22594,23170,23731,24279,24811,25329,25832,26319,
        26790,27245,27683,28105,28510,28898,29268,29621,29956,30273,30571,30852,31113,
        31356,31580,31785,31971,32137,32285,32412,32521,32609,32678,32728,32757,32767
    };
    const auto one=[&](unsigned at) {
        const auto step=at&63u;
        switch (at>>6) {
            case 0: return quarter[step];
            case 1: return quarter[64-step];
            case 2: return -quarter[step];
            default: return -quarter[64-step];
        }
    };
    const auto head=phase>>24;
    const auto a=one(head), b=one((head+1)&255u);
    const auto f=static_cast<int>((phase>>16)&255u);
    return a+(b-a)*f/256;
}
struct Synth {
    std::uint32_t phase{}, noise=0x7a3d52b1u;
    int sample(unsigned frame) noexcept {
        constexpr std::array<unsigned,6> pitch{140,176,220,198,165,118};
        constexpr std::array<int,4> level{52,90,170,360};
        const auto phrase=frame/half, pos=frame%half;
        const auto vibrato=static_cast<std::uint32_t>((std::uint64_t(frame)*5<<32)/rate);
        const auto step=static_cast<std::int64_t>((std::uint64_t(pitch[phrase%pitch.size()])<<32)/rate);
        phase+=static_cast<std::uint32_t>(step+step*8*tone(vibrato)/(1000*32767));
        constexpr unsigned quiet=18000, quietEnd=22320;
        if (pos>quiet && pos<quietEnd && phrase%3==0) {
            noise^=noise<<13; noise^=noise>>17; noise^=noise<<5;
            const auto env=tone(static_cast<std::uint32_t>((std::uint64_t(pos-quiet)<<31)/(quietEnd-quiet)));
            return static_cast<int>(std::int64_t(static_cast<int>(noise>>16)-32768)*env*180/(32767LL*1000));
        }
        const auto edge=std::min(600u,std::min(pos,half-pos));
        const auto harmonics=100*tone(phase)+27*tone(2u*phase)+13*tone(4u*phase)+7*tone(15u*phase);
        return static_cast<int>(std::int64_t(harmonics)*level[phrase%level.size()]*edge/(100LL*1000*600));
    }
};

File create(const File& folder,const File& destination,std::stop_token stop) {
    dd::checkpoint(stop);
    const auto dir=nativePath(folder), dest=nativePath(destination);
    if (dir.empty() || !dir.is_absolute() || dest.parent_path()!=dir ||
        !destination.getFileName().startsWith("VoxGleam-Synthetic-") ||
        !fs::is_directory(fs::symlink_status(dir)) || folder.isSymbolicLink())
        throw dd::Invalid("expected a real selected output directory");
    dd::Batch batch(dest,false);
    const auto path=batch.stage/fileName;
    // Use exclusive creation inside the fresh stage. Record the file as
    // ours only after creation, so cleanup never unlinks a preexisting name.
#if JUCE_WINDOWS
    auto* handle=::_wfopen(path.c_str(),L"wbx");
#else
    auto* handle=std::fopen(path.c_str(),"wbx");
#endif
    if (!handle) throw dd::Invalid("cannot create synthetic WAV");
    const auto closeFile=[](std::FILE* stream) { (void)std::fclose(stream); };
    std::unique_ptr<std::FILE,decltype(closeFile)> file(handle,closeFile);
    (void)batch.create(fileName);
    auto write=[&](const void* data,std::size_t n) {
        if (std::fwrite(data,1,n,file.get())!=n) throw dd::Invalid("cannot write synthetic WAV");
    };
    std::array<unsigned char,44> head{};
    std::memcpy(head.data(),"RIFF",4);
    std::memcpy(head.data()+8,"WAVEfmt ",8);
    std::memcpy(head.data()+36,"data",4);
    const auto put=[&](std::size_t at,std::uint32_t value,unsigned size) {
        for (unsigned i=0;i<size;++i) head[at+i]=static_cast<unsigned char>(value>>(8*i));
    };
    put(4,36+frames*2,4); put(16,16,4); put(20,1,2); put(22,1,2);
    put(24,rate,4); put(28,rate*2,4); put(32,2,2); put(34,16,2); put(40,frames*2,4);
    write(head.data(),head.size());
    Synth synth;
    constexpr unsigned block=2048;
    std::array<unsigned char,block*2> pcm{};
    for (unsigned at=0;at<frames;) {
        dd::checkpoint(stop);
        const auto n=std::min(block,frames-at);
        for (unsigned i=0;i<n;++i) {
            const auto sample=static_cast<std::uint16_t>(std::clamp(synth.sample(at+i),-32768,32767));
            pcm[2*i]=static_cast<unsigned char>(sample);
            pcm[2*i+1]=static_cast<unsigned char>(sample>>8);
        }
        write(pcm.data(),n*2);
        at+=n;
    }
    if (std::fclose(file.release())!=0) throw dd::Invalid("cannot finish synthetic WAV");
    batch.publish(stop);
    return destination.getChildFile(fileName);
}
} // namespace demo

class Workbench final : public Component, public FileDragAndDropTarget, private Timer
#if VG_MAC_ANALYSIS
    , private KeyListener
#endif
{
public:
    Workbench() {
        setLookAndFeel(&theme);
        for (auto* c : std::array<Component*, 28>{&open, &openRoom, &clearRoom, &pickOutput, &analyze,
                 &cancel, &exportFolder, &refresh, &play, &stop, &loop, &reveal, &noVote, &goal, &devices,
                 &name, &dryLine, &roomLine, &rate, &duration, &diag, &status, &clock, &wave, &tab, &channel, &openProject, &saveProject})
            addAndMakeVisible(*c);
        for (size_t i = 0; i < buttons.size(); ++i) {
            auto& button = buttons[i];
            addAndMakeVisible(button);
            button.setButtonText(String::charToString(static_cast<juce_wchar>('A' + i)));
            button.onClick = [this,i] { selectLane(i); };
#if VG_MAC_ANALYSIS
            button.setWantsKeyboardFocus(true);
            button.setMouseClickGrabsKeyboardFocus(true);
            button.setTooltip(tr("← → 切换试听"));
            button.setDescription(tr("使用左右方向键切换匿名试听，不改变播放位置。"));
            button.addKeyListener(this);
#endif
        }
        tab.setToggleState(true, dontSendNotification);
        addAndMakeVisible(rackTab);
        addChildComponent(rackPanel);
#if VG_MAC_RACK_CAPTURE_APP
        rackTab.setButtonText(tr("机架与录音"));
        rackTab.setTitle(tr(VG_MAC_PRINTED_VOCAL_APP?"停止态机架和干湿双轨录音 · 试装版":
            "停止态机架和原始干声录音 · 测试版"));
        rackPanel.onBlocked=[this](const String& why) { if (!rackVisible) statusText(why); };
#elif VG_MAC_RAW_CAPTURE_APP
        rackTab.setButtonText(tr("录音"));
        rackTab.setTitle(tr("录制原始干声 · 测试版"));
#endif
#if VG_MAC_CAPTURE_WORKSPACE
        rackPanel.analysisReleased=[this] {
            return rackVisible && !chooser && !projectSwitch && !output.opened() && !output.player.isPlaying()
#if VG_MAC_ANALYSIS
                && !macReleaseBlocked
#endif
                ;
        };
#endif
        addAndMakeVisible(suggestionButton);
        addAndMakeVisible(recoveryGuide);
        recoveryGuide.setComponentID("analysis.takeRecovery");
        recoveryGuide.setTooltip(tr("准备中断录音的原目录和副本位置；不扫描或写入文件。"));
        recoveryGuide.onClick=[this] {
            if (!offlineQuitScope() || interactionsLocked()) return;
            recoveryGuideOpen=!recoveryGuideOpen;
            update();
            if (recoveryGuideOpen) recoveryPanel.focusFirst();
        };
        addChildComponent(recoveryPanel);
        recoveryPanel.setComponentID("analysis.takeRecovery.panel");
        addAndMakeVisible(demoButton);
        demoButton.setName(demoButton.getButtonText());
        demoButton.onClick=[this] { pickDemo(); };
        suggestionButton.setTitle(tr("在本地草稿中审阅参数建议"));
        suggestionButton.onClick=[this]{ openDraft(); };
        wave.startSelection=[this]{ closeDraft(); };
        addAndMakeVisible(undoRange);
        undoRange.setTooltip(tr("撤销最近一次波形选区调整；不会恢复旧的盲听结果。"));
        undoRange.onClick=[this] {
            if (!canUndoRange()) return;
            const auto previous=rangeUndo->frames;
            changeRange(previous.first,previous.second,false);
        };
        tab.onClick = [this] { showRack(false); };
        rackTab.onClick = [this] { showRack(true); };
#if VG_MAC_TIMELINE_ENTRY
        addAndMakeVisible(timelineTab);
        timelineTab.setComponentID("workbench.timeline");
        timelineTab.onClick=[this]{showTimeline();};
#endif
#if VOXGLEAM_DESKTOP_SMOKE
        rackPanel.onStateChanged = [this](auto state) {
            if (rackProof_) std::cerr << "RACK_STATE " << static_cast<int>(state)
                                     << " armed=" << rackPanel.armEnabled() << std::endl;
        };
#endif
        analyze.getProperties().set("primary", true);
        analyze.setColour(TextButton::textColourOffId, graph);
        for (auto* l : {&rate, &duration, &roomLine, &status}) l->setColour(Label::textColourId, muted);
        diag.setMultiLine(true);
        diag.setReadOnly(true);
        diag.setScrollbarsShown(true);
        diag.setColour(TextEditor::backgroundColourId, face);
        diag.setColour(TextEditor::textColourId, fg);
        diag.setColour(TextEditor::outlineColourId, line);
        diag.setFont(Font(FontOptions(13.5f)));
        status.setMinimumHorizontalScale(.8f);
        clock.setFont(Font(FontOptions(17.5f)));
        dryLine.setFont(Font(FontOptions(13.5f)));
        goal.addItem(tr("自然"), 1); goal.addItem(tr("清晰"), 2); goal.addItem(tr("温暖"), 3);
        goal.setTitle(tr("候选优先方向"));
        goal.setTooltip(tr("候选优先，不调节力度"));
        goal.setSelectedId(1, dontSendNotification);
        goal.onChange = [this] { invalidate(); statusText(tr("已切换候选优先方向，请重新生成盲听。")); update(); };
        channel.addItem(tr("左声道"), 1); channel.addItem(tr("右声道"), 2);
        channel.setTextWhenNothingSelected(tr("选择声道…"));
        channel.onChange = [this] { rangeUndo.reset(); invalidate(); statusText(tr("已切换声道，请生成新的盲听。")); update(); };
        open.onClick = [this] { pick(false, false); };
        openProject.onClick = [this] { chooseProject(false); };
        saveProject.onClick = [this] { chooseProject(true); };
        openRoom.onClick = [this] { pick(true, false); };
        clearRoom.onClick = [this] { room = File(); invalidate(); update(); };
        pickOutput.onClick = [this] { pick(false, true); };
        analyze.onClick = [this] { startRun(); };
        cancel.onClick = [this] { worker.request_stop(); cancel.setEnabled(false); statusText(tr("正在取消…")); };
#if JUCE_WINDOWS || VG_MAC_ANALYSIS
        refresh.onClick = [this] { enumerate(); };
        addAndMakeVisible(copyListen);
        copyListen.setName(copyListen.getButtonText());
#if VG_MAC_ANALYSIS
        copyListen.setTooltip(tr("在访达中定位试听 WAV，不启动播放"));
        devices.setTitle(tr("选择试听输出，不打开麦克风"));
#else
        copyListen.setTooltip(tr("复制仅含字母 WAV 的目录路径，不启动播放"));
#endif
        copyListen.onClick = [this] { locateAudition(); };
        addAndMakeVisible(disconnectListen);
        disconnectListen.setName(disconnectListen.getButtonText());
        disconnectListen.setTooltip(tr("关闭应用的试听输出。不会刷新或切换设备。"));
        disconnectListen.onClick = [this] {
#if VG_MAC_ANALYSIS
            if (rackVisible || !output.opened() || !releaseMacOutput()) return;
#else
            if (interactionsLocked() || !isolatedAnalysisOwner() || !output.opened()) return;
            const auto position=output.player.position();
            pendingSeek=clipsReady && position<static_cast<size_t>(clipsReady->length) ? position : 0;
            output.close(); // Existing app-side close path; no hardware drain claim.
#endif
            devices.setSelectedId(0,dontSendNotification);
            statusText(tr("试听输出已断开，再播放需重新选设备。"));
            update();
        };
#else
        // File-only Analysis builds have no device picker or in-app playback.
        removeChildComponent(&devices);
        addAndMakeVisible(playbackMode);
        playbackMode.setText(tr("应用内播放未启用"), dontSendNotification);
 #if JUCE_MAC
        refresh.setButtonText(tr("定位试听目录"));
 #else
        refresh.setButtonText(tr("复制试听目录路径"));
 #endif
        refresh.setName(refresh.getButtonText());
        refresh.onClick = [this] { locateAudition(); };
#endif
#if VG_MAC_ANALYSIS
        devices.onChange = [this] {
            // JUCE may deliver the selection after Play opened that exact item.
            // Do not disconnect the new route, or retry a quarantined close.
            if (macReleaseBlocked) return;
            if (output.opened() && openedItem!=devices.getSelectedId() && !releaseMacOutput()) return;
            update(); // a choice is not a play command
        };
        play.onClick = [this] { playPause(); };
        stop.onClick = [this] {
            if (!releaseMacOutput()) return;
            pendingSeek=0;
            update();
        };
#else
#if JUCE_WINDOWS
        devices.onChange = [this] {
            // Selection can notify after an explicit Play already opened this row.
            if (output.opened() && winOpenedItem!=devices.getSelectedId()) stopOutput();
            update(); // choosing a row alone never opens an endpoint
        };
#else
        devices.onChange = [this] { stopOutput(); update(); };
#endif
        play.onClick = [this] { playPause(); };
        stop.onClick = [this] { output.player.setPlaying(false); output.player.seek(0); pendingSeek = 0; };
#endif
        loop.setClickingTogglesState(true);
        loop.onClick = [this] { output.player.setLooping(loop.getToggleState()); };
        reveal.onClick = [this] { revealSession(false); };
        noVote.onClick = [this] { revealSession(true); };
        exportFolder.onClick = [this] {
#if VOXGLEAM_DESKTOP_SMOKE
            if (smokeParent.isDirectory() && chosen && !exported.isDirectory() && !busy)
                std::cerr << "AUDITION_EXPORT_CLICK" << std::endl;
#endif
            if (!busy && exported.isDirectory()) exported.getChildFile("selected.wav").revealToUser();
            else if (!busy && chosen && !chooser) pickExport();
            else if (!busy && !clipsReady && session.isDirectory())
                session.getChildFile("analysis.json").revealToUser();
        };
#if JUCE_WINDOWS || VG_MAC_ANALYSIS
        addAndMakeVisible(focusDifference);
        focusDifference.setComponentID("analysis.focusDifference");
        focusDifference.setName(focusDifference.getButtonText());
        focusDifference.setDescription(tr("定位当前两个匿名字母差异较集中的约三秒片段，不会开始播放或循环。"));
        focusDifference.onClick = [this] { locateAuditionDifference(); };
#endif
        wave.choose = [this](uint64_t l, uint64_t r) { changeRange(l, r); };
        wave.seek = [this](uint64_t at) {
            if (!source || !clipsReady || end <= start) return;
            pendingSeek = static_cast<size_t>(std::clamp(at, start, end - 1) - start);
            if (output.opened()) output.player.seek(pendingSeek);
        };
        devices.setTextWhenNothingSelected(tr("选择输出…"));
        devices.setTextWhenNoChoicesAvailable(tr("没有可用输出"));
        update();
        startTimerHz(15);
    }
    void requestWorkbenchQuit();
    ~Workbench() override {
#if VG_MAC_TIMELINE_ENTRY
        closeTimeline(false);
#endif
#if VG_MAC_ANALYSIS
        for (auto& button : buttons) button.removeKeyListener(this);
#endif
        closeDraft();
        worker.request_stop();
        if (worker.joinable()) worker.join();
        stopOutput();
        setLookAndFeel(nullptr);
    }

    bool isInterestedInFileDrag(const StringArray& f) override {
        return !rackVisible && !interactionsLocked() && f.size()==1 &&
            (File(f[0]).hasFileExtension("wav") || File(f[0]).hasFileExtension("vgproject"));
    }
    void filesDropped(const StringArray& f, int, int) override {
        if (isInterestedInFileDrag(f)) openLocalFile(File(f[0]));
    }
    void paint(Graphics& g) override {
        g.fillAll(bg);
        g.setColour(face);
        g.fillRect(getLocalBounds().removeFromTop(52));
        if (rackVisible) {
            g.setColour(muted);
            g.setFont(13.f);
#if VG_MAC_RACK_CAPTURE_APP
            g.drawText(tr(VG_MAC_PRINTED_VOCAL_APP?"VoxGleam  /  机架与干湿双轨 · 试装":
                "VoxGleam  /  机架与原始干声 · 测试"),12,0,320,52,Justification::centredLeft);
#elif VG_MAC_RAW_CAPTURE_APP
            g.drawText(tr("VoxGleam  /  原始干声录音 · 测试"),12,0,290,52,Justification::centredLeft);
#else
            g.drawText(tr("VoxGleam  /  实时机架"),12,0,220,52,Justification::centredLeft);
#endif
            return;
        }
        g.fillRect(getLocalBounds().removeFromBottom(64));
        g.setColour(line);
        g.drawHorizontalLine(51, 0.f, static_cast<float>(getWidth()));
        g.drawHorizontalLine(getHeight() - 64, 0.f, static_cast<float>(getWidth()));
        g.drawVerticalLine(188, 52.f, static_cast<float>(getHeight() - 64));
        g.drawVerticalLine(getWidth() - 252, 52.f, static_cast<float>(getHeight() - 64));
        g.setColour(muted);
        g.setFont(12.f);
        g.drawText(tr("文件"), 12, 62, 80, 19, Justification::centredLeft);
        g.drawText(tr("诊断"), getWidth() - 238, 62, 80, 19, Justification::centredLeft);
    }
    void resized() override {
        auto r = getLocalBounds();
        auto toolbar = r.removeFromTop(52).reduced(10, 8);
        open.setBounds(toolbar.removeFromLeft(78));
        toolbar.removeFromLeft(8); name.setBounds(toolbar.removeFromLeft(std::min(260, getWidth() / 5)));
        rate.setBounds(toolbar.removeFromLeft(80));
        exportFolder.setBounds(toolbar.removeFromRight(88));
        toolbar.removeFromRight(7);
        pickOutput.setBounds(toolbar.removeFromRight(92));
        tab.setBounds(getWidth()/2 - 80, 8, 78, 36);
        rackTab.setBounds(getWidth()/2 + 2, 8, 78, 36);
#if VG_MAC_TIMELINE_ENTRY
        timelineTab.setBounds(getWidth()/2 + 85, 8, 100, 36);
#endif
        rackPanel.setBounds(r);
        auto footer = r.removeFromBottom(64).reduced(10, 10);
        stop.setBounds(footer.removeFromLeft(44).reduced(2, 3));
        play.setBounds(footer.removeFromLeft(62).reduced(2, 3));
        loop.setBounds(footer.removeFromLeft(54).reduced(2, 3));
        clock.setBounds(footer.removeFromLeft(112).reduced(5, 0));
        reveal.setBounds(footer.removeFromRight(130).reduced(2, 3));
        noVote.setBounds(footer.removeFromRight(72).reduced(2, 3));
        for (int i = 3; i >= 0; --i) buttons[static_cast<size_t>(i)].setBounds(footer.removeFromRight(47).reduced(3, 3));
        status.setBounds(footer.reduced(6, 0));
        auto left = r.removeFromLeft(188).reduced(10, 10);
        left.removeFromTop(25);
        dryLine.setBounds(left.removeFromTop(31));
        roomLine.setBounds(left.removeFromTop(30));
        auto roomControls = left.removeFromTop(33);
        openRoom.setBounds(roomControls.removeFromLeft(114).reduced(0, 2));
        clearRoom.setBounds(roomControls.reduced(4, 2));
        channel.setBounds(left.removeFromTop(35).reduced(0, 2));
        auto projectRow = left.removeFromTop(34);
        openProject.setBounds(projectRow.removeFromLeft(projectRow.getWidth() / 2).reduced(0, 2));
        saveProject.setBounds(projectRow.reduced(4, 2));
        refresh.setBounds(left.removeFromBottom(26).reduced(0, 1));
#if JUCE_WINDOWS || VG_MAC_ANALYSIS
        devices.setBounds(left.removeFromBottom(33).reduced(0, 2));
        copyListen.setBounds(left.removeFromBottom(28).reduced(0, 2));
        disconnectListen.setBounds(left.removeFromBottom(28).reduced(0, 2));
#else
        playbackMode.setBounds(left.removeFromBottom(33).reduced(0, 2));
#endif
        auto right = r.removeFromRight(252).reduced(11, 10);
        right.removeFromTop(25);
        auto actions = right.removeFromBottom(33);
        goal.setBounds(actions.removeFromLeft(62).reduced(0, 2));
        analyze.setBounds(actions.removeFromLeft(115).reduced(4, 2));
        cancel.setBounds(actions.reduced(0, 2));
        right.removeFromBottom(4);
        auto guides = right.removeFromBottom(31).reduced(0,2);
        suggestionButton.setBounds(guides.removeFromLeft(guides.getWidth()/2).reduced(1,0));
        recoveryGuide.setBounds(guides.reduced(1,0));
        right.removeFromBottom(4);
        diag.setBounds(right);
        recoveryPanel.setBounds(right);
        auto center = r.reduced(7, 9);
        auto rangeRow=center.removeFromBottom(25);
        undoRange.setBounds(rangeRow.removeFromRight(84).reduced(2,1));
#if JUCE_WINDOWS || VG_MAC_ANALYSIS
        focusDifference.setBounds(rangeRow.removeFromRight(86).reduced(2,1));
#endif
        duration.setBounds(rangeRow);
        wave.setBounds(center);
        demoButton.setBounds(center.withSizeKeepingCentre(144,32).translated(0,36));
    }

    void openLocalFile(const File& file) {
        if (file.hasFileExtension("vgproject")) restoreProject(file);
        else openDry(file);
    }
private:
    struct ProjectEdits {
        fs::path dry, room;
        std::uint64_t first{},last{};
        int goalId{},channelId{};
        String history;
        bool operator==(const ProjectEdits&) const=default;
    };
    enum class ProjectPhase { inspect, review, chooseSave, saving, load };
    struct ProjectSwitch {
        File selection;
        ProjectEdits original;
        ProjectPhase phase{ProjectPhase::inspect};
        bool replacingDry{};
        std::optional<project::Inspection> checked;
        std::shared_ptr<Source> checkedDry;
    };
    using Switch=std::shared_ptr<ProjectSwitch>;
    enum class QuitPhase { review, chooseSave, saving };
    struct QuitAttempt {
        const ProjectEdits edits;
        const uint64_t generation;
        QuitPhase phase{QuitPhase::review};
    };
    using Quit=std::shared_ptr<QuitAttempt>;
#if defined(VOXGLEAM_PROJECT_OPEN_FIXTURE)
    friend struct ProjectOpenFixture;
    std::function<void(std::function<void(int)>)> reviewForFixture;
    std::function<void(const Switch&)> saveForFixture;
#endif
    void openDry(const File& input);
    void load(const File& input,const File& demoFolder={});
    void createDemo(const File& folder);
    void startRun();
    void startExport(const File&);
    bool saveProjectTo(const File&, const Switch& thenOpen={}, const Quit& thenQuit={});
    void completeWorkbenchQuit();
    void answerQuit(const Quit&, int);
    void finishQuit(const Quit&, const String&);
    bool isolatedAnalysisOwner() const {
#if VG_MAC_CAPTURE_WORKSPACE
        if (!rackPanel.allowsAnalysis()) return false;
#endif
        return !rackVisible && !rackPanel.armEnabled() &&
               rackPanel.state()==voxgleam::rack::PanelState::disconnected;
    }
    bool offlineQuitScope() const {
        return isolatedAnalysisOwner() && !output.opened() && !output.player.isPlaying();
    }
    bool ownsQuit(const Quit& attempt, QuitPhase phase) const {
        return attempt && quitAttempt==attempt && attempt->phase==phase;
    }
    bool quitSaveSelectionCurrent(const Quit& attempt) const {
        return ownsQuit(attempt,QuitPhase::chooseSave) && offlineQuitScope() && !hasOpenDraft() &&
               generation==attempt->generation && projectEdits()==attempt->edits;
    }
    void restoreProject(const File&);
    void inspectProject(const Switch&);
    void finishSwitch(const Switch&, const String&);
    void chooseSwitch(const Switch&, bool offerSave, int button);
    void loadCheckedProject(const Switch&);
    bool owns(const Switch& op, ProjectPhase phase) const {
        return op && projectSwitch==op && op->phase==phase && !rackVisible;
    }
    bool interactionsLocked() const {
#if VG_MAC_TIMELINE_ENTRY
        if(timelineDialog_) return true;
#endif
#if VG_MAC_ANALYSIS
        if (macReleaseBlocked) return true;
#endif
        return busy || chooser || projectSwitch || quitAttempt;
    }
    bool demoEmpty() const {
        return !rackVisible && !source && dry==File() && room==File() &&
               activeProject.empty() && session==File();
    }
    String currentHistory() const {
        return chosen ? chosen->id : revealed ? "none" : previousChoice;
    }
    ProjectEdits projectEdits() const {
        return {nativePath(dry),nativePath(room),start,end,goal.getSelectedId(),
                channel.getSelectedId(),currentHistory()};
    }
    bool projectDirty() const { return (dry!=File() || room!=File()) && (!savedEdits || *savedEdits!=projectEdits()); }
    bool canSaveProject() const {
        return source && end>start && (source->info.channels==1 || channel.getSelectedId()>0);
    }
    bool hasOpenDraft() const { return draftWindow_ && draftWindow_->isVisible(); }
    bool draftContext() const {
        // The shipping rack in this revision has inventory/backing preview
        // only and no recorder/streamer. Never authorize from the rack; adding
        // realtime I/O requires this gate to use its trusted transport owner.
        // Manifest selection, validation and no-overwrite saving do not
        // change the draft's source. Do not revoke its applied review just
        // because the user reopens the current project or cancels a switch.
        return !rackVisible && (!busy || projectSwitch) && (!chooser || projectChooser) &&
               !rackPanel.armEnabled() &&
               rackPanel.state() == voxgleam::rack::PanelState::disconnected &&
               source.has_value() && start < end && end <= source->info.totalFrames &&
               (source->info.channels==1 || channel.getSelectedId()>0) && dry != File();
    }
    void closeDraft() { draftWindow_.reset(); }
    void openDraft() {
        if (interactionsLocked() || !draftContext()) return;
        if (draftWindow_ && draftWindow_->isVisible()) { draftWindow_->activate(); return; }
        closeDraft();
        if (draftOwnerEpoch_==(std::numeric_limits<std::uint64_t>::max)()) return;
        const auto epoch=++draftOwnerEpoch_;
        const auto aim=goal.getSelectedId()==2 ? trial::Aim::clarity :
                       goal.getSelectedId()==3 ? trial::Aim::warmth : trial::Aim::natural;
        const auto origin=dry;
        const auto revision=source->info.revision;
        const auto range=api::SampleRange{start,end-start};
        const auto lane=source->info.channels==1 ? std::optional<unsigned>{} :
                                                   std::optional<unsigned>(static_cast<unsigned>(channel.getSelectedId()-1));
        const auto sourceName=origin.getFileName();
        const auto rr=source->info.sampleRate;
        const auto text=sourceName+"  ·  "+timeAt(static_cast<double>(start)/rr)+" – "+timeAt(static_cast<double>(end)/rr);
        const auto current=[safe=SafePointer<Workbench>(this),epoch,origin,revision,range,lane] {
            if (!safe || safe->draftOwnerEpoch_!=epoch || !safe->draftContext() ||
                safe->dry!=origin || safe->source->info.revision!=revision ||
                safe->start!=range.startFrame || safe->end-safe->start!=range.frameCount) return false;
            return lane ? safe->channel.getSelectedId()==static_cast<int>(*lane)+1 : safe->source->info.channels==1;
        };
        bool smoke=false;
#if VOXGLEAM_DESKTOP_SMOKE
        smoke=draftProof_;
        if (smoke) SystemClipboard::copyTextToClipboard(
            R"({"schemaVersion":1,"params":{"hpfHz":75,"eq[0].hz":2200,"eq[0].db":-3}})");
#endif
        try {
            draftWindow_=std::make_unique<draftUI::Window>(api::SuggestionDraft::Selection{
                nativePath(origin),revision,range,lane},epoch,aim,text,current,smoke);
            draftWindow_->activate();
#if VOXGLEAM_DESKTOP_SMOKE
            if (smoke) std::cerr<<"DRAFT_OPEN "<<start<<" "<<end<<" output="<<output.opened()<<std::endl;
#endif
        } catch (const std::exception& e) {
            statusText(tr("无法打开离线建议：")+String::fromUTF8(e.what()));
        }
    }
#if VG_MAC_TIMELINE_ENTRY
    void showTimeline() {
        // Separate file-only preview. Never enters Rack, changes device
        // ownership, probes a selected route, or opens an existing project.
        if(!isShowing() || interactionsLocked() || !offlineQuitScope() || hasOpenDraft() ||
           Component::getCurrentlyModalComponent())return;
        auto safe=SafePointer<Workbench>(this);
        timelineEntry::Window::Ports services{
            [safe]() -> voxgleam::desktop::timeline_project_executor::Serial::Queue {
                if(!safe || !safe->timelineDialog_ || !safe->timelineDialog_->isShowing() ||
                   !safe->offlineQuitScope())return {};
                if(!safe->timelineWorker_)safe->timelineWorker_=std::make_unique<timelineBoot::Worker>();
                return safe->timelineWorker_->queue();
            },
            [](auto action,std::stop_token stop){return timelineBoot::run(action,stop);},
            [safe](const auto& project) -> timelineEntry::Window::Page {
                if(!safe || !safe->timelineWorker_ || !safe->timelineDialog_ ||
                   !safe->timelineDialog_->isShowing() || !safe->offlineQuitScope())return {};
                auto mounted=timelineBoot::mount(project,*safe->timelineWorker_);
                if(!mounted)return {};
                const SafePointer<voxgleam::desktop::mac_timeline_project_controller::Workspace> page(mounted.get());
                return {std::move(mounted),[page]{if(page)page->retire();}};
            }};
        try {
            timelineDialog_=std::make_unique<timelineEntry::Window>(std::move(services),bg);
            auto window=SafePointer<timelineEntry::Window>(timelineDialog_.get());
            window->centreAroundComponent(this,660,440);
            window->enterModalState(true,ModalCallbackFunction::create([safe,window](int){
                if(safe && window && safe->timelineDialog_.get()==window.getComponent())safe->closeTimeline(true);
            }),false);
        } catch(...) {closeTimeline(false);statusText(tr("无法打开剪辑工程入口。"));}
        update();
    }
    void closeTimeline(bool redraw) {
        if(!timelineDialog_)return;
        auto closed=std::move(timelineDialog_);
        closed->retire();closed->exitModalState(0);closed.reset();
        if(redraw)update();
    }
#endif
    void showRack(bool next) {
#if VG_MAC_TIMELINE_ENTRY
        if(timelineDialog_)return;
#endif
        if (next == rackVisible || chooser || projectSwitch || quitAttempt) return;
#if VOXGLEAM_HAS_DEVICE_WORKSPACE
        if (!next) {
            rackPanel.requestAnalysis([safe=SafePointer<Workbench>(this)] {
                if (safe && safe->rackVisible && !safe->projectSwitch) safe->applyRackVisibility(false);
            });
            return;
        }
#endif
        applyRackVisibility(next);
    }
    void applyRackVisibility(bool next) {
#if VG_MAC_CAPTURE_WORKSPACE
        if (!next && !rackPanel.allowsAnalysis()) return;
#endif
#if VG_MAC_RACK_CAPTURE_APP
        if (next && hasOpenDraft()) {
            statusText(tr("请先另存参数建议或主动关闭草稿，再切换机架与录音。"));
            return;
        }
#endif
#if VG_MAC_ANALYSIS
        // Stay on Analysis until its exact registration has been retired.
        if (next && !releaseMacOutput()) return;
#endif
        closeDraft();
        rackVisible = next;
        if (next && (demoPending || demoLoading)) worker.request_stop();
        if (next && listenPending) worker.request_stop();
        if (next) {
            // Keep source/range/choice and offline work, but stop any explicitly
            // opened Analysis output. The rack never inherits the endpoint.
            const auto cursor = output.opened() ? output.player.position() : pendingSeek;
            stopOutput();
            pendingSeek = cursor;
            devices.setSelectedId(0,dontSendNotification);
#if VG_MAC_CAPTURE_WORKSPACE
            if (!rackPanel.enteredRack(!output.opened() && !output.player.isPlaying())) {
                rackVisible=false;
                statusText(tr("尚未确认试听释放，无法进入录音。"));
                update();
                return;
            }
#elif VOXGLEAM_HAS_DEVICE_WORKSPACE
            // A paused player or EOF does not prove that an output was released.
            rackPanel.enteredRack(!output.opened());
#endif
#if VOXGLEAM_DESKTOP_SMOKE
            if (rackProofOccupied_) rackPanel.showOccupied();
#endif
#if !VOXGLEAM_HAS_DEVICE_WORKSPACE
        } else {
            rackPanel.leave();
#endif
        }
        tab.setToggleState(!next,dontSendNotification);
        rackTab.setToggleState(next,dontSendNotification);
        for (auto* c : getChildren())
            if (c != &tab && c != &rackTab && c != &rackPanel)
                c->setVisible(!next);
        rackPanel.setVisible(next);
        update();
        repaint();
#if VOXGLEAM_DESKTOP_SMOKE
        if (rackProof_) std::cerr << "RACK_TAB " << (next ? "rack" : "analysis")
                                 << " output=" << output.opened()
                                 << " state=" << static_cast<int>(rackPanel.state())
                                 << " armed=" << rackPanel.armEnabled()
                                 << " source=" << bool(source)
                                 << " start=" << start << " end=" << end << std::endl;
#endif
    }
    void timerCallback() override {
        if (rackVisible) return;
#if VG_MAC_ANALYSIS
        if (!macReleaseBlocked && ((output.deviceListStale() && devices.getNumItems()>0) ||
                                   (output.opened() && output.failed()))) {
            devices.clear(dontSendNotification);
            if (!releaseMacOutput()) return;
            statusText(tr("输出已变化。请刷新并手动选择。"));
            update();
        }
#else
        if (output.deviceListStale() && devices.getNumItems() > 0) {
            stopOutput(); devices.clear(dontSendNotification);
            statusText(tr("输出列表已变化。请刷新并手动选择。"));
            update();
        } else if (output.opened() && output.failed()) {
            stopOutput(); devices.setSelectedId(0, dontSendNotification);
            statusText(tr("输出已断开。请刷新并手动选择设备。"));
            update();
        }
#endif
        auto pos = pendingSeek;
        if (output.opened()) pos = output.player.position();
        if (source) {
            clock.setText(timeAt(static_cast<double>(start + pos) / source->info.sampleRate), dontSendNotification);
            wave.cursor = static_cast<double>(start + pos) / source->info.totalFrames;
            wave.repaint();
        }
        const auto caption = output.player.isPlaying() ? tr("暂停") : tr("播放");
        if (play.getButtonText() != caption) play.setButtonText(caption);
    }
    static void checkListenFolder(const File& current, const File& outputFolder,
                                  voxgleam::desktop::anonymous_listen::Shape shape,
                                  std::stop_token token) {
        namespace listen = voxgleam::desktop::anonymous_listen;
        namespace dd = voxgleam::app::detail;
        if (outputFolder.getParentDirectory()!=current) throw dd::Invalid("unowned audition folder");
        listen::detail::requireSession(nativePath(current));
        const auto folder=nativePath(outputFolder);
        listen::detail::requireSession(folder);
        const auto bytes=static_cast<std::uint32_t>(shape.frames)*4;
        unsigned found=0;
        for (const auto& item: fs::directory_iterator(folder)) {
            dd::checkpoint(token);
#if JUCE_MAC
            // Finder may add its own hidden view-state file to a visited folder.
            if (item.path().filename()==".DS_Store" &&
                item.symlink_status().type()==fs::file_type::regular) continue;
#endif
            unsigned i=0;
            for (;i<shape.tracks;++i)
                if (item.path().filename()==fs::path(std::string(1,static_cast<char>('A'+i))+".wav")) break;
            if (i==shape.tracks || (found & (1u<<i))) throw dd::Invalid("unexpected audition entry");
            std::array<unsigned char,56> header{};
            const auto info=listen::detail::laneRevision(item.path());
            if (info.fileBytes!=bytes+header.size()) throw dd::Invalid("audition WAV size changed");
            std::ifstream in(item.path(),std::ios::binary);
            if (!in.read(reinterpret_cast<char*>(header.data()),header.size()) ||
                !listen::detail::canonical(header,shape,bytes))
                throw dd::Invalid("audition WAV header changed");
            found|=1u<<i;
        }
        if (found!=(1u<<shape.tracks)-1) throw dd::Invalid("audition WAV missing");
    }

    void locateAudition() {
        namespace listen = voxgleam::desktop::anonymous_listen;
        if (rackVisible || interactionsLocked() || !clipsReady || session==File()) return;
        if (clipsReady->count<2 || clipsReady->count>4 ||
            (clipsReady->rate!=44100 && clipsReady->rate!=48000) ||
            clipsReady->length<=0 || clipsReady->length>clipsReady->rate*api::maxSelectionSeconds) {
            statusText(tr("试听文件不可用，请重新生成。"));
            return;
        }
        const listen::Shape shape{static_cast<unsigned>(clipsReady->count),
                                  static_cast<unsigned>(clipsReady->rate),
                                  static_cast<uint64_t>(clipsReady->length)};
        const auto current=session;
        const auto cached=listenFolder;
        const auto suffix=cached==File() ? Uuid().toString().toStdString() : std::string{};
        if (worker.joinable()) worker.join();
        const auto gen=++generation;
        busy=listenPending=true;
        statusText(cached==File() ? tr("正在准备匿名试听副本…") : tr("正在校验试听目录…"));
        update();
        try {
            worker=std::jthread([safe=SafePointer<Workbench>(this),gen,current,cached,suffix,shape](std::stop_token token) {
                File prepared;
                try {
                    if (cached==File())
                        prepared=asFile(listen::publish(nativePath(current),suffix,shape,token));
                    else {
                        checkListenFolder(current,cached,shape,token);
                        prepared=cached;
                    }
                } catch (const api::detail::Cancelled&) {}
                catch (const std::exception&) { /* Leave this listening session intact. */ }
                MessageManager::callAsync([safe,gen,current,prepared,token] {
                    if (!safe || safe->generation!=gen || !safe->listenPending) return;
                    safe->busy=safe->listenPending=false;
                    const bool currentSession=safe->session==current && safe->clipsReady;
                    if (currentSession && prepared!=File()) safe->listenFolder=prepared;
                    if (!currentSession || token.stop_requested() || safe->rackVisible) {
                        safe->statusText(prepared==File() ? tr("已取消定位试听目录。") :
                                                             tr("已取消定位；试听副本仍保存在本地。"));
                    } else if (prepared==File()) {
                        safe->statusText(tr("试听目录不可用，请重新生成盲听。"));
#if VOXGLEAM_DESKTOP_SMOKE
                        if (safe->smokeParent.isDirectory()) std::cerr << "AUDITION_LOCATION_UNAVAILABLE" << std::endl;
#endif
                    } else {
#if JUCE_MAC
                        // JUCE revealToUser selects this directory in its parent,
                        // where the original session's reveal.json is visible.
                        if (prepared.isDirectory() && !prepared.isSymbolicLink() && prepared.startAsProcess())
                            safe->statusText(tr("已打开匿名试听目录。"));
                        else
                            safe->statusText(tr("无法打开试听目录，请重新生成盲听。"));
#else
                        const auto path=prepared.getFullPathName();
                        bool copied=false;
                        if (prepared.isDirectory() && !prepared.isSymbolicLink()) {
                            SystemClipboard::copyTextToClipboard(path);
                            copied=SystemClipboard::getTextFromClipboard()==path;
                        }
                        safe->statusText(copied ? tr("已复制试听目录路径。") :
                                                  tr("未能复制试听目录路径，可重试。"));
#if VOXGLEAM_DESKTOP_SMOKE
                        if (safe->smokeParent.isDirectory() && copied)
                            std::cerr << "AUDITION_LOCATION_COPIED" << std::endl;
#endif
#endif
                    }
                    safe->update();
                });
            });
        } catch (const std::exception&) {
            busy=listenPending=false;
            statusText(tr("无法准备试听目录。"));
            update();
        }
    }
#if VG_MAC_ANALYSIS
    bool releaseMacOutput() {
        if (!output.opened()) return true;
        const auto position=output.player.position();
        if (clipsReady && position<static_cast<size_t>(clipsReady->length)) pendingSeek=position;
        macReleaseBlocked=!output.close();
        if (!macReleaseBlocked) return true;
        devices.clear(dontSendNotification);
        statusText(tr("未确认断开，请重试断开。"));
        update();
        return false;
    }
#endif
    void enumerate() {
#if VG_MAC_ANALYSIS
        if (interactionsLocked() || !isolatedAnalysisOwner() || !releaseMacOutput()) return;
#endif
        output.rescan();
        devices.clear(dontSendNotification);
        auto names = output.devices();
#if VG_MAC_ANALYSIS
        for (int i=0;i<names.size();++i) devices.addItem(names[i],output.itemId(i));
        devices.setSelectedId(0,dontSendNotification);
#else
        for (int i = 0; i < names.size(); ++i) devices.addItem(names[i], i + 1);
#endif
        statusText(names.isEmpty() ? tr("未找到输出设备；仍可分析和导出。") : output.backend() + tr("：请选择输出。"));
        update();
    }
#if VG_MAC_ANALYSIS
    void stopOutput() {
        macReleaseBlocked=!output.close();
        if (macReleaseBlocked) devices.clear(dontSendNotification);
        pendingSeek=0;
    }
#else
    void stopOutput() { output.close(); pendingSeek = 0; }
#endif
    void invalidate() {
        closeDraft();
        listenFolder=File();
        previousAuditionLane.reset();
        differenceCues={};
        stopOutput(); clipsReady.reset(); session = File(); exported = File(); diagnostics = var(); previousChoice.clear(); revealed = false; chosen.reset(); selected = 0;
    }
    void statusText(const String& s) { status.setText(s, dontSendNotification); }
#if VG_MAC_ANALYSIS
    // Listeners are attached only to anonymous lane buttons; transport,
    // waveform, text editing and device controls keep their own key handling.
    bool keyPressed(const KeyPress& key, Component* origin) override {
        const auto code=key.getKeyCode();
        if (key.getModifiers().isAnyModifierKeyDown() ||
            (code!=KeyPress::leftKey && code!=KeyPress::rightKey) ||
            rackVisible || macReleaseBlocked || interactionsLocked() || !clipsReady ||
            clipsReady->count<2 || clipsReady->count>static_cast<int>(buttons.size()))
            return false;
        const auto count=static_cast<size_t>(clipsReady->count);
        for (size_t i=0; i<count; ++i) {
            if (origin!=&buttons[i] || !buttons[i].isEnabled()) continue;
            const auto next=(i+(code==KeyPress::rightKey ? 1 : count-1))%count;
            if (!buttons[next].isEnabled()) return false;
            selectLane(next);
            if (buttons[next].isShowing()) buttons[next].grabKeyboardFocus();
            return true;
        }
        return false;
    }
#endif
    void selectLane(size_t lane) {
        if (interactionsLocked() || !clipsReady || lane >= static_cast<size_t>(clipsReady->count)) return;
        if (lane!=selected) previousAuditionLane=selected;
        selected = lane;
        if (output.opened()) output.player.select(lane);
        update();
#if VOXGLEAM_DESKTOP_SMOKE
        if (smokeParent.isDirectory()) std::cerr << "AUDITION_LANE " << lane << std::endl;
#endif
    }
#if JUCE_WINDOWS || VG_MAC_ANALYSIS
    [[nodiscard]] bool canLocateAuditionDifference() const {
        return !rackVisible && !interactionsLocked() && clipsReady && previousAuditionLane &&
            *previousAuditionLane!=selected && clipsReady->count>=2 && clipsReady->count<=4 &&
            *previousAuditionLane<static_cast<size_t>(clipsReady->count) &&
            selected<static_cast<size_t>(clipsReady->count);
    }
    void locateAuditionDifference() {
        if (!canLocateAuditionDifference()) return;
        if (!source || end<=start || end>source->info.totalFrames || clipsReady->length<=0 ||
            clipsReady->rate!=source->info.sampleRate || static_cast<uint64_t>(clipsReady->length)!=end-start) {
            statusText(tr("试听与选区不对齐，请重新生成。"));
            return;
        }
        const auto [lo,hi]=std::minmax(*previousAuditionLane,selected);
        const auto& cue=differenceCues[lo][hi];
        const auto length=static_cast<uint64_t>(clipsReady->length);
        if (!cue || cue->startFrame>=length || !cue->frameCount || cue->frameCount>length-cue->startFrame) {
            statusText(tr("这两轨没有差异明显集中的片段"));
            return;
        }
        const auto at=start+cue->startFrame;
        wave.seek(at); // Reuse the regular timeline/pending seek; never start the transport.
        statusText(tr("已定位 ") + timeAt(static_cast<double>(at)/source->info.sampleRate));
        update();
    }
#endif
    void playPause() {
        if (interactionsLocked() || !clipsReady) return;
#if VG_MAC_ANALYSIS
        if (!isolatedAnalysisOwner() || macReleaseBlocked) return;
        if (output.opened() && openedItem!=devices.getSelectedId()) {
            // A menu change can precede its asynchronous JUCE onChange. Only
            // this explicit click may start the new row, after confirmed release.
            const auto requested=devices.getSelectedId();
            const bool invalidated=output.deviceListStale() || output.failed();
            if (!releaseMacOutput()) return;
            if (invalidated || output.deviceListStale()) {
                devices.clear(dontSendNotification);
                statusText(tr("试听输出已变化。请重新选择。"));
                update(); return;
            }
            if (requested<=0 || devices.getSelectedId()!=requested || !clipsReady ||
                interactionsLocked() || !isolatedAnalysisOwner()) { update(); return; }
            // open() below validates that this exact ID still matches the live endpoint.
        }
#elif JUCE_WINDOWS
        // A device callback can invalidate the route before our next UI timer.
        // Match the timer's refusal now, without trying another endpoint.
        const auto staleList=output.deviceListStale() && devices.getNumItems()>0;
        if (staleList || (output.opened() && output.failed())) {
            stopOutput();
            winOpenedItem=0;
            if (staleList) devices.clear(dontSendNotification);
            else devices.setSelectedId(0,dontSendNotification);
            play.setButtonText(tr("播放"));
            statusText(staleList ? tr("输出列表已变化。请刷新并手动选择。")
                                 : tr("输出已断开。请刷新并手动选择设备。"));
            update();
            return;
        }
        if (output.opened() && winOpenedItem!=devices.getSelectedId()) {
            // A still-pending ComboBox callback must not send Play to the old speaker.
            stopOutput();
            if (devices.getSelectedId()<=0) { update(); return; }
            // WASAPI close is synchronous. Honor this Play on the explicit new
            // row; open() revalidates its scan before starting any stream.
        }
#endif
        if (devices.getSelectedId() <= 0) {
            enumerate();
            return;
        }
        if (!output.opened()) {
#if VG_MAC_ANALYSIS
            openedItem=devices.getSelectedId();
            const auto error=output.open(openedItem,clipsReady);
            if (error.isNotEmpty()) {
                macReleaseBlocked=output.opened();
                devices.clear(dontSendNotification);
                statusText(error); update(); return;
            }
#else
            const auto error = output.open(devices.getText(), *clipsReady);
            if (error.isNotEmpty()) {
                devices.setSelectedId(0, dontSendNotification);
                statusText(error); return;
            }
#if JUCE_WINDOWS
            winOpenedItem=devices.getSelectedId(); // valid only while this exact open is held
#endif
#endif
            output.player.select(selected);
            output.player.setLooping(loop.getToggleState());
            output.player.seek(pendingSeek);
        }
#if VG_MAC_ANALYSIS
        if (output.failed()) {
            devices.clear(dontSendNotification);
            if (releaseMacOutput()) statusText(tr("试听输出已变化。请重新选择。"));
            update(); return;
        }
#endif
        if (!output.player.isPlaying() && output.player.position() >= static_cast<size_t>(clipsReady->length))
            output.player.seek(0);
        output.player.setPlaying(!output.player.isPlaying());
        update();
    }
    using Picked=std::function<void(Workbench&, File)>;
    void launchChooser(String title, File initial, String filter, int flags, bool forProject, Picked picked, bool useNative=true) {
        if (chooser || chooserEpoch==(std::numeric_limits<std::uint64_t>::max)()) return;
        const auto epoch=++chooserEpoch;
        chooser=std::make_unique<FileChooser>(std::move(title),std::move(initial),std::move(filter),useNative);
        projectChooser=forProject;
        update();
        chooser->launchAsync(flags,[safe=SafePointer<Workbench>(this),epoch,picked=std::move(picked)]
                (const FileChooser& dialog) {
            if (!safe || safe->chooser.get()!=&dialog || safe->chooserEpoch!=epoch) return;
            const auto target=dialog.getResult();
            // Leave the native callback before destroying its chooser.
            MessageManager::callAsync([safe,epoch,target,picked] {
                if (!safe || !safe->chooser || safe->chooserEpoch!=epoch) return;
                safe->chooser.reset();
                safe->projectChooser=false;
                // All selection continuations are for this exact chooser.
                picked(*safe,target);
                if (safe) safe->update();
            });
        });
    }
    void pickDemo() {
        if (interactionsLocked() || !demoEmpty()) return;
        launchChooser(parent==File() ? tr("选择合成示例和试听结果的保存位置") : tr("选择合成示例的保存位置"),File(),String{},
                      FileBrowserComponent::openMode | FileBrowserComponent::canSelectDirectories,
                      false,[](Workbench& self,File picked) {
            if (picked!=File()) self.createDemo(picked);
        },false); // No native helper executable for the synthetic-demo picker.
    }
    void pick(bool isRoom, bool isDir) {
        if (interactionsLocked()) return;
        launchChooser(isDir ? tr("选择用于创建新会话的文件夹") :
                     isRoom ? tr("选择环境声 WAV") : tr("选择干声 WAV"),
                     isDir ? parent : File(),isDir ? String{} : "*.wav",
                     FileBrowserComponent::openMode |
                     (isDir ? FileBrowserComponent::canSelectDirectories : FileBrowserComponent::canSelectFiles),
                     false,[isRoom,isDir](Workbench& self,File picked) {
            if (picked==File() || self.interactionsLocked() || self.rackVisible) return;
            if (isDir) {
                if (picked.isDirectory()) {
                    self.parent=picked;
                    self.statusText(tr("新会话保存到：")+picked.getFileName());
                }
            } else if (isRoom) {
                if (!wav(picked) || picked==self.dry) {
                    self.statusText(tr("请选择与干声不同的环境声 WAV。")); return;
                }
                self.room=picked; self.invalidate(); self.statusText(tr("已添加环境声。"));
            } else self.openDry(picked);
        });
    }
    void chooseProject(bool write, const Switch& thenOpen={}, const Quit& thenQuit={}) {
        if (rackVisible || busy || chooser || (write && !canSaveProject()) ||
            (thenOpen ? !owns(thenOpen,ProjectPhase::chooseSave) : bool(projectSwitch)) ||
            (thenQuit ? !write || thenOpen || !quitSaveSelectionCurrent(thenQuit)
                      : bool(quitAttempt))) return;
        auto initial = write ? dry.getParentDirectory().getNonexistentChildFile("VoxGleam",".vgproject",false) :
                       dry != File() ? dry.getParentDirectory() : File();
        launchChooser(write ? tr("保存工程副本") : tr("打开工程"),initial,"*.vgproject",
                      (write ? FileBrowserComponent::saveMode : FileBrowserComponent::openMode)
                          | FileBrowserComponent::canSelectFiles, true,
                      [write,thenOpen,thenQuit](Workbench& self, File picked) {
            if (thenOpen && !self.owns(thenOpen,ProjectPhase::chooseSave)) return;
            if (thenQuit && !self.ownsQuit(thenQuit,QuitPhase::chooseSave)) return;
            if (picked==File()) {
                if (thenOpen) self.finishSwitch(thenOpen,tr("已取消切换。"));
                if (thenQuit) self.finishQuit(thenQuit,tr("未选择保存位置，未退出。"));
                return;
            }
            if (!write) { self.restoreProject(picked); return; }
            if (!picked.hasFileExtension("vgproject")) picked=picked.withFileExtension("vgproject");
            if (self.saveProjectTo(picked,thenOpen,thenQuit)) return;
            if (thenOpen) self.finishSwitch(thenOpen,tr("当前工程未保存，未切换。"));
            if (thenQuit) self.finishQuit(thenQuit,tr("当前工程未保存，未退出。"));
        });
    }
    void pickExport() {
        if (interactionsLocked()) return;
#if VOXGLEAM_DESKTOP_SMOKE
        if (smokeParent.isDirectory()) { startExport(smokeParent); return; }
#endif
        launchChooser(tr("为所选版本选择一个新导出目录的保存位置"),parent,{},
                      FileBrowserComponent::openMode | FileBrowserComponent::canSelectDirectories,
                      false,[](Workbench& self,File picked) {
            if (picked.isDirectory() && !self.interactionsLocked() && !self.rackVisible) self.startExport(picked);
        });
    }
    struct RangeUndo { Wave::Range frames; int channelId; };
    std::optional<RangeUndo> rangeUndo;
    bool canUndoRange() const {
        return !rackVisible && !interactionsLocked() && canSaveProject() && rangeUndo &&
               rangeUndo->channelId==channel.getSelectedId();
    }
    void changeRange(uint64_t first, uint64_t last, bool remember=true) {
        if (!source || interactionsLocked()) return;
        const auto& i = source->info;
        if (last>i.totalFrames || last<=first || last-first>uint64_t(i.sampleRate)*api::maxSelectionSeconds ||
            last-first<std::min<uint64_t>(i.sampleRate/2,i.totalFrames)) {
            statusText(tr("选区超出范围。")); return;
        }
        if (first==start && last==end) return;
        if (remember) rangeUndo=RangeUndo{{start,end},channel.getSelectedId()};
        else rangeUndo.reset();
        start=first; end=last;
        invalidate(); // An old vote or rendered candidate never follows a range edit.
        statusText(remember ? tr("选区已更新。") : tr("已撤销选区调整。"));
        update();
    }
    void revealSession(bool noPreference) {
        if (interactionsLocked() || !clipsReady || revealed || !session.isDirectory()) return;
        auto map = json(session.getChildFile("reveal.json"));
        const auto* rows = map.getProperty("tracks", {}).getArray();
        const auto levelInfo = json(session.getChildFile("levels.json"));
        const auto id = map.getProperty("sessionId", {}).toString();
        if (!rows || rows->size() != clipsReady->count || id.isEmpty() ||
            id != levelInfo.getProperty("sessionId", {}).toString() ||
            static_cast<int>(map.getProperty("schemaVersion", 0)) != 1) {
            statusText(tr("揭晓文件无效，未显示参数。")); return;
        }
        String desc = noPreference ? tr("偏好：无") : tr("偏好：") + String::charToString(static_cast<juce_wchar>('A' + selected));
        String pickedId;
        int i = 0;
        for (const auto& row : *rows) {
            const String label = String::charToString(static_cast<juce_wchar>('A' + i++));
            auto nameOfLane = row.getProperty("id", {}).toString();
            if (row.getProperty("label", {}).toString() != label || nameOfLane.isEmpty() ||
                !nameOfLane.containsOnly("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") ||
                nameOfLane.length() > 40) {
                statusText(tr("揭晓文件不匹配，未显示参数。")); return;
            }
            if (static_cast<size_t>(i - 1) == selected) pickedId = nameOfLane;
            const auto displayName = nameOfLane == "dry" ? tr("原声") : nameOfLane == "natural" ? tr("自然") :
                                     nameOfLane == "clear" ? tr("清晰") : nameOfLane == "warm" ? tr("温暖") : tr("未知");
            desc += "\n" + label + "  " + displayName;
        }
        if (!noPreference) {
            auto params = preset(session, pickedId);
            if (!params) {
                statusText(tr("所选预设不存在或超出安全范围。")); return;
            }
            chosen = Choice{selected, pickedId, *params};
        }
        revealed = true; revealedText = desc;
        statusText(tr("已揭晓。本次偏好不修改原文件。")); update();
#if VOXGLEAM_DESKTOP_SMOKE
        if (smokeParent.isDirectory())
            std::cerr << "AUDITION_VOTE " << (noPreference ? "none" : std::to_string(selected)) << std::endl;
#endif
    }
    void update();
#if VOXGLEAM_DESKTOP_SMOKE
public:
    void smokeRack(File input, bool occupied, bool roundTrip = false) {
        rackProof_ = true;
        rackProofOccupied_ = occupied;
        rackProofRoundTrip_ = roundTrip;
        load(input);
    }
    void smoke(File input, File outParent) { smokeParent = parent = outParent; autoRun = true; load(input); }
    void smokeDraft(File input,File parent) {
        draftProof_=true;
        smoke(input,parent);
    }
private:
public:
    void smokeSave(File input, File target) {
        proofProject = true;
        proofTarget = target;
        load(input);
    }
    void smokeOpen(File target) {
        proofProject = true;
        restoreProject(target);
    }
private:
    bool proofProject{}, rackProof_{}, rackProofOccupied_{}, rackProofRoundTrip_{};
    File proofTarget;
    bool autoRun{},draftProof_{};
    File smokeParent;
#endif
    Theme theme;
    TextButton open{tr("打开干声")}, openRoom{tr("加环境声")}, clearRoom{tr("×")}, pickOutput{tr("输出位置")},
               analyze{tr("分析与盲听")}, cancel{tr("取消")}, exportFolder{tr("打开结果")},
               refresh{tr("刷新输出设备")}, play{tr("播放")}, stop{tr("归零")}, loop{tr("循环")},
               reveal{tr("选择并揭晓")}, noVote{tr("无偏好")}, tab{tr("分析")};
    TextButton recoveryGuide{tr("中断恢复")};
    desktop::RecoveryHandoffPanel recoveryPanel;
    bool recoveryGuideOpen{};
    TextButton undoRange{tr("撤销选区")};
#if JUCE_WINDOWS || VG_MAC_ANALYSIS
    TextButton focusDifference{tr("定位差异")};
#endif
    TextButton openProject{tr("打开工程")}, saveProject{tr("保存工程")}, rackTab{tr("机架")};
#if VG_MAC_TIMELINE_ENTRY
    TextButton timelineTab{tr("剪辑工程")};
    std::unique_ptr<timelineBoot::Worker> timelineWorker_;
    std::unique_ptr<timelineEntry::Window> timelineDialog_;
#endif
    // The visible recorder has no production lease and this build cannot
    // start either transport. Switch to requireOwners before binding them.
#if VG_MAC_RACK_CAPTURE_APP
    mac_capture_app::RackCaptureWorkspace rackPanel;
#elif VG_MAC_RAW_CAPTURE_APP
    // This exclusive test bundle never constructs the old native rack reader.
    mac_capture_app::Workspace rackPanel;
#elif VOXGLEAM_ENABLE_DIRECTION_DEVICE_PICKER
    DirectionPickerWorkspace rackPanel;
#elif defined(__APPLE__) && VOXGLEAM_ENABLE_MAC_DEVICE_WORKSPACE
    MacRackWorkspace rackPanel;
#elif defined(_WIN32) && VOXGLEAM_ENABLE_WINDOWS_DEVICE_WORKSPACE
    WinRackWorkspace rackPanel;
#else
    RackWithScenes rackPanel{rackScene::TransportBinding::noInAppTransportsInThisBuild};
#endif
    TextButton suggestionButton{tr("离线建议")}, demoButton{tr("试用合成示例")};
    std::unique_ptr<draftUI::Window> draftWindow_;
    std::uint64_t draftOwnerEpoch_{};
    std::array<TextButton, 4> buttons;
    ComboBox goal, devices, channel;
#if VG_MAC_ANALYSIS
    TextButton copyListen{tr("定位试听目录")}, disconnectListen{tr("断开试听输出")};
    bool macReleaseBlocked{};
    int openedItem{};
#elif JUCE_WINDOWS
    int winOpenedItem{};
    TextButton copyListen{tr("复制试听目录路径")}, disconnectListen{tr("断开试听输出")};
#else
    Label playbackMode;
#endif
    File listenFolder;
    bool listenPending{};
    Label name, dryLine, roomLine, rate, duration, status, clock;
    TextEditor diag;
    Wave wave;
    File dry, room, parent, session, exported;
    std::optional<Source> source;
    using DifferenceCues=std::array<std::array<std::optional<api::SampleRange>,4>,4>;
    DifferenceCues differenceCues{}; // Only the upper triangle; no candidate identities.
    std::optional<size_t> previousAuditionLane;
#if VG_MAC_ANALYSIS
    std::shared_ptr<const ClipSet> clipsReady;
#else
    std::unique_ptr<ClipSet> clipsReady;
#endif
    std::unique_ptr<FileChooser> chooser;
    std::uint64_t chooserEpoch{};
    bool projectChooser{};
    Switch projectSwitch;
    Quit quitAttempt;
    fs::path activeProject;
    std::optional<ProjectEdits> savedEdits;
    var diagnostics;
    String revealedText, previousChoice;
    struct Choice { size_t lane; String id; voxgleam::dsp::Params preset; };
    std::optional<Choice> chosen;
    uint64_t start{}, end{}, generation{};
    size_t selected{}, pendingSeek{};
    bool busy{}, revealed{}, rackVisible{}, demoPending{}, demoLoading{};
#if VG_MAC_ANALYSIS
    MacAnalysisOutput output;
#else
    Output output;
#endif
    std::jthread worker;
};

void Workbench::requestWorkbenchQuit() {
#if VG_MAC_TIMELINE_ENTRY
    if(timelineDialog_) {closeTimeline(true);return;}
#endif
    if (quitAttempt) return;
#if VG_MAC_CAPTURE_WORKSPACE
    if (rackVisible) {
        rackPanel.requestQuit([safe=SafePointer<Workbench>(this)] {
            if (!safe || !safe->rackVisible || !safe->rackPanel.allowsAnalysis()) return;
            // The usual unsaved-project check follows, after capture drain.
            safe->applyRackVisibility(false);
            safe->requestWorkbenchQuit();
        });
        return;
    }
#endif
#if VG_MAC_ANALYSIS
    if (output.opened()) {
        if (!releaseMacOutput()) return;
        devices.setSelectedId(0,dontSendNotification);
        update();
    }
#endif
#if JUCE_WINDOWS
    using analysisOutput::HeldOutputBlocker;
    if (output.opened() && isolatedAnalysisOwner()) {
        const auto blocker=analysisOutput::protectHeldOutputQuit({
            !rackVisible,!rackPanel.armEnabled(),rackPanel.state()==voxgleam::rack::PanelState::disconnected,
            output.opened(),bool(busy || chooser || projectSwitch),hasOpenDraft(),projectDirty()});
        switch (blocker) {
            case HeldOutputBlocker::fileOperation:
                statusText(tr("文件操作尚未结束，完成或取消后再退出。")); return;
            case HeldOutputBlocker::openDraft:
                statusText(tr("请先另存参数或关闭离线建议，再退出。")); return;
            case HeldOutputBlocker::dirtyProject:
                statusText(tr("请先保存更改，或断开试听输出后再退出。")); return;
            case HeldOutputBlocker::none: break;
        }
    }
#endif
    // Non-offline scopes keep the old quit delegation. This does not stop,
    // inspect or synthesize a receipt for a native device, writer or stream.
    if (!offlineQuitScope()) { completeWorkbenchQuit(); return; }
    if (busy || chooser || projectSwitch) {
        statusText(tr("文件操作尚未结束。处理完毕后请再次退出。"));
        return;
    }
    if (hasOpenDraft()) {
        // The .vgproject format cannot retain a D7 draft, and its window can
        // own a separate chooser/render. Keep it and let that owner finish.
        statusText(tr("请先在离线建议中另存参数或主动关闭草稿，再退出。"));
        return;
    }
    if (!projectDirty()) { completeWorkbenchQuit(); return; }
    const auto attempt=std::make_shared<QuitAttempt>(QuitAttempt{projectEdits(),generation});
    quitAttempt=attempt;
    update();
    auto review=std::make_unique<AlertWindow>(tr("退出 VoxGleam？"),
        tr("当前工程有未保存的更改。继续编辑、保存副本，或不保存退出。"),
        MessageBoxIconType::WarningIcon,this);
    review->addButton(tr("继续编辑"),0,KeyPress(KeyPress::escapeKey),KeyPress(KeyPress::returnKey));
    review->addButton(tr("不保存并退出"),1);
    if (canSaveProject()) review->addButton(tr("保存副本并退出"),2);
    review.release()->enterModalState(true,ModalCallbackFunction::create(
        [safe=SafePointer<Workbench>(this),attempt](int button) {
            if (safe) safe->answerQuit(attempt,button);
        }),true);
}

void Workbench::completeWorkbenchQuit() {
#if VOXGLEAM_HAS_DEVICE_WORKSPACE
    rackPanel.requestQuit([safe=SafePointer<Workbench>(this)] {
        if (safe) juce::JUCEApplicationBase::quit();
    });
#else
    juce::JUCEApplicationBase::quit();
#endif
}

void Workbench::answerQuit(const Quit& attempt, int button) {
    if (!ownsQuit(attempt,QuitPhase::review)) return;
    if (button!=1 && button!=2) { finishQuit(attempt,tr("已取消退出。")); return; }
    if (!offlineQuitScope() || busy || chooser || projectSwitch || hasOpenDraft() ||
        generation!=attempt->generation || projectEdits()!=attempt->edits) {
        finishQuit(attempt,tr("当前工作已变化，未退出。"));
        return;
    }
    if (button==1) {
        quitAttempt.reset();
        completeWorkbenchQuit();
        return;
    }
    if (!canSaveProject() || chooserEpoch==(std::numeric_limits<std::uint64_t>::max)()) {
        finishQuit(attempt,tr("当前工程不能保存，未退出。"));
        return;
    }
    attempt->phase=QuitPhase::chooseSave;
    chooseProject(true,{},attempt);
}

void Workbench::finishQuit(const Quit& attempt, const String& message) {
    if (!attempt || quitAttempt!=attempt) return;
    quitAttempt.reset();
    statusText(message);
    update();
}

void Workbench::update() {
    const bool hasSource = source.has_value();
    const bool ready = clipsReady != nullptr;
    const auto draftAllowed=draftContext();
    const auto locked=interactionsLocked();
#if VG_MAC_TIMELINE_ENTRY
    timelineTab.setEnabled(!locked && offlineQuitScope() && !hasOpenDraft());
#endif
    suggestionButton.setEnabled(draftAllowed && !locked);
    const bool canShowGuide = !locked && offlineQuitScope();
    if (!canShowGuide) recoveryGuideOpen=false;
    recoveryGuide.setEnabled(canShowGuide);
    recoveryGuide.setButtonText(recoveryGuideOpen ? tr("返回诊断") : tr("中断恢复"));
    recoveryPanel.setHandoffActive(recoveryGuideOpen);
    recoveryPanel.setVisible(recoveryGuideOpen);
    diag.setVisible(!rackVisible && !recoveryGuideOpen);
    demoButton.setVisible(demoEmpty());
    demoButton.setEnabled(!locked && demoEmpty());
    if (!draftAllowed && draftWindow_) draftWindow_->revokeOfflineReview();
    open.setEnabled(!locked); openRoom.setEnabled(!locked); clearRoom.setEnabled(!locked && room != File());
    pickOutput.setEnabled(!locked); goal.setEnabled(!locked); cancel.setEnabled(busy);
    const bool stereo = hasSource && source->info.channels == 2;
    const bool channelReady = !stereo || channel.getSelectedId() > 0;
    channel.setVisible(!rackVisible && stereo); channel.setEnabled(stereo && !locked);
    analyze.setEnabled(!locked && canSaveProject());
    openProject.setEnabled(!locked);
    saveProject.setEnabled(!locked && canSaveProject());
    undoRange.setVisible(!rackVisible && hasSource);
    undoRange.setEnabled(canUndoRange());
    wave.locked = locked || !channelReady;
    if (wave.locked || !hasSource || wave.a!=start || wave.b!=end) wave.cancelDrag();
    wave.channel = channelReady ? (stereo ? channel.getSelectedId() - 1 : 0) : -1;
#if VG_MAC_ANALYSIS
    play.setEnabled(!locked && ready && !macReleaseBlocked);
    loop.setEnabled(!locked && ready && !macReleaseBlocked);
    refresh.setEnabled(!locked && !macReleaseBlocked);
    devices.setEnabled(!locked && !macReleaseBlocked && devices.getNumItems()>0);
    copyListen.setEnabled(!rackVisible && !locked && ready);
    disconnectListen.setVisible(!rackVisible && output.opened());
    disconnectListen.setEnabled(!rackVisible && output.opened());
    disconnectListen.setButtonText(macReleaseBlocked?tr("重试断开"):tr("断开试听输出"));
    if (macReleaseBlocked) statusText(tr("未确认断开，请重试断开。"));
#elif JUCE_WINDOWS
    play.setEnabled(!locked && ready); loop.setEnabled(!locked && ready);
    refresh.setEnabled(!locked); devices.setEnabled(!locked);
    copyListen.setEnabled(!rackVisible && !locked && ready);
    const bool canDisconnect=isolatedAnalysisOwner() && output.opened();
    disconnectListen.setVisible(canDisconnect);
    disconnectListen.setEnabled(canDisconnect && !locked);
#else
    play.setEnabled(false); loop.setEnabled(false);
    refresh.setEnabled(!rackVisible && !locked && ready);
#endif
#if JUCE_WINDOWS || VG_MAC_ANALYSIS
    focusDifference.setVisible(!rackVisible && ready);
    const auto focusAllowed=canLocateAuditionDifference();
    focusDifference.setEnabled(focusAllowed);
    focusDifference.setTooltip(focusAllowed
        ? tr("定位当前两轨差异最集中的片段；不开始播放、不循环。可切换两个字母并再次定位。")
        : tr("先切到另一个字母，再定位两轨差异。"));
#endif
    stop.setEnabled(!locked && ready);
    reveal.setEnabled(!locked && ready && !revealed); noVote.setEnabled(!locked && ready && !revealed);
    exportFolder.setButtonText(exported.isDirectory() ? tr("打开导出") : chosen || ready ? tr("导出所选") : tr("打开诊断"));
    exportFolder.setEnabled(!locked && session.isDirectory() && (chosen.has_value() || !ready));
    for (size_t i = 0; i < buttons.size(); ++i) {
        buttons[i].setEnabled(!locked && ready && i < static_cast<size_t>(clipsReady->count));
        buttons[i].setToggleState(ready && i == selected, dontSendNotification);
        const auto label = String::charToString(static_cast<juce_wchar>('A' + i));
        buttons[i].setButtonText(chosen && chosen->lane == i ? label + " *" : label);
    }
    name.setText(dry != File() ? dry.getFileName() : tr("未打开文件"), dontSendNotification);
    dryLine.setText(tr("干声  ") + (dry == File() ? tr("未选") : dry.getFileName()), dontSendNotification);
    roomLine.setText(tr("环境  ") + (room == File() ? tr("未选") : room.getFileName()), dontSendNotification);
    if (hasSource) {
        rate.setText(String(source->info.sampleRate / 1000.0, 1) + " kHz", dontSendNotification);
        auto t = [this](uint64_t frame) { return timeAt(static_cast<double>(frame) / source->info.sampleRate); };
        duration.setText(tr("选区  ") + t(start) + "  –  " + t(end) + "   /   " + t(source->info.totalFrames), dontSendNotification);
    } else {
        rate.setText({}, dontSendNotification); duration.setText({}, dontSendNotification);
        clock.setText("00:00.000", dontSendNotification);
    }
    String info;
    if (diagnostics.isObject()) {
        const auto peak = static_cast<double>(diagnostics.getProperty("samplePeakLinear", 0.));
        info = tr("峰值  ") + (peak > 0. && std::isfinite(peak) ? String(20. * std::log10(peak), 1) + " dBFS" : tr("未测"));
        info += "\n" + tr("底噪  ") + value(diagnostics, "noiseFloorDbfs", "dBFS");
        info += "\n" + tr("有效发声  ") + value(diagnostics, "voicedSec", "s");
        info += "\n" + tr("齿音事件  ") + value(diagnostics, "sibilantEvents", "", 0);
        if (const auto* warnings = diagnostics.getProperty("warnings", {}).getArray()) {
            for (const auto& w : *warnings) {
                const auto code = w.toString();
                if (code == "NO_ROOM_SAMPLE") continue;
                if (code == "ROOM_UNRELIABLE") info += "\n" + tr("环境段不够稳定，底噪未测。");
                else if (code == "NEAR_FULL_SCALE") info += "\n" + tr("峰值接近满刻度。");
                else if (code == "SUSPECT_CLIPPING") info += "\n" + tr("检测到可能削波。");
                else if (code == "RECORD_AGAIN_CLIPPING") info += "\n" + tr("削波过重，建议重录。");
                else if (code == "NO_RELIABLE_VOICING") info += "\n" + tr("有效发声不足。");
                else if (code == "TOO_SHORT") info += "\n" + tr("有效声音不足 8 秒，请扩大选区。");
                else if (code == "SUSTAINED_TONE") info += "\n" + tr("片段太像持续单音，建议选另一段。");
                else info += "\n" + code;
            }
        }
        if (const auto* events = diagnostics.getProperty("events", {}).getArray()) {
            int n = 0;
            for (const auto& e : *events) {
                if (n >= 8) break;
                const auto tag = e.getProperty("tag", {}).toString();
                if (tag != "flat_top" && tag != "high_unvoiced_contrast") continue;
                ++n;
                const auto origin = source ? static_cast<double>(start) / source->info.sampleRate : 0.;
                const auto stamp = timeAt(origin + static_cast<double>(e.getProperty("startSec", 0.)));
                info += "\n" + stamp + "  " + (tag == "flat_top" ? tr("削波候选") : tr("齿音候选"));
            }
        }
        if (revealed) info += "\n\n" + revealedText;
        else if (ready) {
            const auto last = String::charToString(static_cast<juce_wchar>('A' + clipsReady->count - 1));
#if JUCE_WINDOWS || VG_MAC_ANALYSIS
            info += tr("\n\n先听 A–") + last + tr("，再选偏好或无偏好。");
#else
            info += tr("\n\n外部试听：A.wav 至 ") + last + tr(".wav");
#endif
        }
    } else {
        info = busy ? tr("正在处理，结果将显示在此。") : tr("打开干声后，拖拉选区，再生成等响盲听。\n\n仅处理本地音频。不访问麦克风。");
    }
    if (previousChoice.isNotEmpty()) {
        const auto label = previousChoice == "dry" ? tr("原声") : previousChoice == "natural" ? tr("自然") :
                           previousChoice == "clear" ? tr("清晰") : previousChoice == "warm" ? tr("温暖") : tr("无偏好");
        info += "\n\n" + tr("上次记录：") + label + tr("。需重新盲听后才可导出。");
    }
    diag.setText(info, false);
    wave.source = hasSource ? &source.value() : nullptr;
    wave.a = start; wave.b = end;
    const auto cursor=output.opened() ? output.player.position() : pendingSeek;
    wave.cursor = hasSource ? static_cast<double>(start+cursor) / source->info.totalFrames : -1.0;
    wave.repaint();
}

void Workbench::createDemo(const File& folder) {
    if (interactionsLocked() || !demoEmpty() ||
        generation>=std::numeric_limits<std::uint64_t>::max()-1) return;
    if (worker.joinable()) worker.join();
    const auto destination=folder.getChildFile("VoxGleam-Synthetic-"+Uuid().toString());
    const auto gen=++generation;
    busy=demoPending=true;
    statusText(tr("正在生成合成示例…"));
    update();
    try {
        worker=std::jthread([safe=SafePointer<Workbench>(this),folder,destination,gen](std::stop_token token) {
            File created;
            try { created=demo::create(folder,destination,token); }
            catch (const api::detail::Cancelled&) {}
            catch (const std::exception&) { /* Leave the empty workbench intact. */ }
            MessageManager::callAsync([safe,gen,folder,created,token] {
                if (!safe || !safe->demoPending || safe->generation!=gen) return;
                safe->busy=safe->demoPending=false;
                // Read the live token: Cancel may arrive after this completion
                // was queued. A just-published copy stays on disk but won't load.
                if (token.stop_requested() || safe->rackVisible) {
                    safe->statusText(created==File() ? tr("已取消生成。") : tr("已取消导入。已保存的示例未删除。"));
                } else if (!safe->demoEmpty()) {
                    safe->update();
                    return;
                } else if (!wav(created)) {
                    safe->statusText(tr("无法创建合成示例。请选择可写的文件夹。"));
                } else {
                    safe->load(created,folder);
                    return;
                }
                safe->update();
            });
        });
    } catch (const std::exception&) {
        busy=demoPending=false;
        statusText(tr("无法开始生成合成示例。"));
        update();
    }
}

void Workbench::load(const File& input,const File& demoFolder) {
    if (interactionsLocked() || rackVisible) return;
    if (!wav(input)) { statusText(tr("请选择可读取的 WAV 文件。")); return; }
    if (worker.joinable()) worker.join();
    activeProject.clear(); savedEdits.reset();
    rangeUndo.reset(); invalidate(); source.reset(); start = end = 0;
    dry = input; channel.setSelectedId(0, dontSendNotification); if (room == dry) room = File();
    const auto gen = ++generation;
    demoLoading=demoFolder!=File();
    busy = true; statusText(tr("读取波形…")); update();
    worker = std::jthread([safe = SafePointer<Workbench>(this), gen, input, demoFolder](std::stop_token token) {
        auto result = std::make_shared<Source>();
        String error;
        try { *result = scan(input, token); }
        catch (const std::exception& e) { error = String::fromUTF8(e.what()); }
        const bool cancelled = token.stop_requested();
        MessageManager::callAsync([safe, gen, result, error, cancelled, demoFolder, token] {
            if (!safe || safe->generation != gen) return;
            // Ordinary load keeps its previous behavior. Only a demo owns
            // its route through this scan and consults cancellation at commit.
            const bool isDemo=demoFolder!=File();
            const bool discard=cancelled || (isDemo && (token.stop_requested() || safe->rackVisible));
            safe->busy=safe->demoLoading=false;
            if (discard || error.isNotEmpty()) {
                safe->dry = File();
                safe->statusText(discard ? tr("已取消打开。") : error);
            } else {
                safe->source = *result;
                if (isDemo && safe->parent==File()) safe->parent=demoFolder;
                safe->end = std::min<uint64_t>(result->info.totalFrames, uint64_t(result->info.sampleRate) * api::maxSelectionSeconds);
                safe->statusText(tr("已打开。拖拉波形可调整选区。"));
            }
            safe->update();
#if VOXGLEAM_DESKTOP_SMOKE
            if (safe->rackProof_) std::cerr << "RACK_SOURCE " << bool(safe->source) << std::endl;
            if (safe->rackProofRoundTrip_ && safe->source) {
                safe->rackProofRoundTrip_ = false;
                safe->rackTab.onClick();
                Timer::callAfterDelay(80, [safe] {
                    if (safe) safe->tab.onClick();
                });
            }
            if (safe->proofTarget != File()) {
                const auto file = safe->proofTarget;
                safe->proofTarget = File();
                if (safe->source) {
                    const auto frames=safe->source->info.totalFrames;
                    const auto first=(frames+4)/8;
                    safe->changeRange(first,std::min<uint64_t>((frames*7+4)/8,first+uint64_t(safe->source->info.sampleRate)*api::maxSelectionSeconds));
                    safe->goal.setSelectedId(2, dontSendNotification);
                    safe->saveProjectTo(file);
                }
            }
            if (safe->autoRun) {
                safe->autoRun = false;
                if (safe->source) safe->startRun();
            }
#endif
        });
    });
}

void Workbench::startRun() {
    if (interactionsLocked() || !source || end <= start) return;
    if (source->info.channels == 2 && channel.getSelectedId() == 0) {
        statusText(tr("请先选择左或右声道。")); return;
    }
    if (!parent.isDirectory()) { pick(false, true); statusText(tr("请选择新会话保存在哪个文件夹。")); return; }
    if (worker.joinable()) worker.join();
    invalidate();
    const auto dest = parent.getChildFile("VoxGleam-" + Time::getCurrentTime().formatted("%Y%m%d-%H%M%S") +
                       "-" + Uuid().toString().substring(0, 8));
    api::Request req;
    req.input = nativePath(dry);
    if (room != File()) req.room = nativePath(room);
    req.output = nativePath(dest);
    req.goal = goal.getSelectedId() == 2 ? "clarity" : goal.getSelectedId() == 3 ? "warmth" : "natural";
    req.range = api::SampleRange{start, end - start};
    req.expectedRevision = source->info.revision;
    if (source->info.channels == 2) req.channel = static_cast<unsigned>(channel.getSelectedId() - 1);
    const auto gen = ++generation;
    busy = true; statusText(tr("分析并生成等响盲听…")); update();
    struct Result {
        api::Status code{api::Status::failed};
        String msg;
        File folder;
        var report;
        std::unique_ptr<ClipSet> audio;
        DifferenceCues cues{};
    };
    worker = std::jthread([safe = SafePointer<Workbench>(this), req = std::move(req), gen, dest](std::stop_token token) {
        auto result = std::make_shared<Result>();
        try {
            const auto run = api::execute(req, token);
            result->code = run.status; result->msg = String::fromUTF8(run.message.c_str());
            if (!token.stop_requested() && !run.session.empty() &&
                (run.status == api::Status::success || run.status == api::Status::unsuitable)) {
                result->folder = asFile(run.session);
                if (result->folder != dest || result->folder.isSymbolicLink())
                    throw std::runtime_error("Unexpected output directory");
                result->report = json(result->folder.getChildFile("analysis.json"));
                if (run.status == api::Status::success) {
                    result->audio = clips(result->folder, token);
#if JUCE_WINDOWS || VG_MAC_ANALYSIS
                    if (const auto* audio=result->audio.get()) {
                        try {
                            const auto length=static_cast<size_t>(audio->length);
                            for (int i=0;i<audio->count && !token.stop_requested();++i) {
                                const std::span<const float> a(audio->at(i),length);
                                for (int j=i+1;j<audio->count && !token.stop_requested();++j) {
                                    const std::span<const float> b(audio->at(j),length);
                                    if (const auto cue=voxgleam::playback::suggestAuditionFocus(
                                            a,b,static_cast<unsigned>(audio->rate),3,token))
                                        result->cues[static_cast<size_t>(i)][static_cast<size_t>(j)]=cue->range;
                                }
                            }
                        } catch (const std::bad_alloc&) {
                            // Cue indexing is optional: keep the decoded session.
                            result->cues={};
                        }
                    }
#endif
                }
            }
        } catch (const std::exception& e) {
            result->code = api::Status::failed;
            result->msg = String::fromUTF8(e.what());
        }
        MessageManager::callAsync([safe, gen, result, token] {
            if (!safe || safe->generation != gen) return;
            safe->busy = false;
            if (token.stop_requested() || result->code == api::Status::cancelled) {
                auto text = tr("已取消，未显示旧结果。");
                if (result->folder.isDirectory()) text = tr("在生成后取消；已保存的会话未删除。");
                safe->statusText(text);
            } else if (result->code == api::Status::success && result->audio) {
                safe->session = result->folder;
                safe->diagnostics = result->report;
                safe->clipsReady = std::move(result->audio);
                safe->differenceCues = std::move(result->cues);
#if JUCE_WINDOWS || VG_MAC_ANALYSIS
                safe->statusText(tr("盲听就绪。选择输出后播放。"));
#else
                safe->statusText(tr("试听 WAV 已生成。"));
#endif
            } else if (result->code == api::Status::unsuitable) {
                safe->session = result->folder;
                safe->diagnostics = result->report;
                if (result->report.getProperty("quality", {}).toString() == "usable")
                    safe->statusText(tr("此选区没有不同的候选。可保留原声，或换一段比较。"));
                else
                    safe->statusText(tr("此选区未生成盲听，请查看录音诊断。"));
            } else safe->statusText(result->msg.isEmpty() ? tr("无法生成盲听。") : result->msg);
            safe->update();
#if VOXGLEAM_DESKTOP_SMOKE
            if (safe->smokeParent.isDirectory() && safe->clipsReady) std::cerr << "AUDITION_UI_READY" << std::endl;
#endif
        });
    });
}

void Workbench::startExport(const File& destParent) {
    if (interactionsLocked() || !chosen || !source || !destParent.isDirectory()) return;
    if (source->info.channels == 2 && !channel.getSelectedId()) return;
    if (worker.joinable()) worker.join();
    stopOutput();
    auto selectedDir = destParent.getChildFile("VoxGleam-Export-" + Time::getCurrentTime().formatted("%Y%m%d-%H%M%S") +
                                               "-" + Uuid().toString().substring(0, 8));
    api::ChoiceExport request;
    request.input = nativePath(dry);
    request.output = nativePath(selectedDir);
    request.range = api::SampleRange{start, end - start};
    request.expectedRevision = source->info.revision;
    request.choiceId = chosen->id.toStdString();
    request.preset = chosen->preset;
    if (source->info.channels == 2) request.channel = static_cast<unsigned>(channel.getSelectedId() - 1);
    const auto gen = ++generation;
    busy = true; statusText(tr("正在从原始选区重新渲染所选版本…")); update();
    worker = std::jthread([safe = SafePointer<Workbench>(this), gen, request = std::move(request), selectedDir](std::stop_token token) {
        const auto outcome = api::exportChoice(request, token);
        const bool cancelled = token.stop_requested();
        MessageManager::callAsync([safe, gen, outcome, selectedDir, cancelled] {
            if (!safe || safe->generation != gen) return;
            safe->busy = false;
            if (outcome.status == api::Status::success) {
                safe->statusText(tr("已导出：") + selectedDir.getFileName());
                safe->exported = selectedDir;
#if VOXGLEAM_DESKTOP_SMOKE
                if (safe->smokeParent.isDirectory()) std::cerr << "AUDITION_EXPORTED" << std::endl;
#endif
            } else if (cancelled || outcome.status == api::Status::cancelled) {
                safe->statusText(tr("已取消导出。"));
            } else {
                safe->statusText(String::fromUTF8(outcome.message.c_str()));
#if VOXGLEAM_DESKTOP_SMOKE
                if (safe->smokeParent.isDirectory()) std::cerr << "AUDITION_EXPORT_ERROR " << outcome.message << std::endl;
#endif
            }
            safe->update();
        });
    });
}

bool Workbench::saveProjectTo(const File& target, const Switch& thenOpen, const Quit& thenQuit) {
    if (busy || chooser || rackVisible || !canSaveProject() ||
        (thenOpen ? !owns(thenOpen,ProjectPhase::chooseSave) || projectEdits()!=thenOpen->original
                  : bool(projectSwitch)) ||
        (thenQuit ? thenOpen || !quitSaveSelectionCurrent(thenQuit) : bool(quitAttempt)))
        return false;
    if (worker.joinable()) worker.join();
    const auto saved=projectEdits();
    project::Project p;
    p.range={start,end-start};
    p.goal=goal.getSelectedId()==2?"clarity":goal.getSelectedId()==3?"warmth":"natural";
    if (source->info.channels==2) p.channel=static_cast<unsigned>(channel.getSelectedId()-1);
    p.history=saved.history;
    p.dryRevision=project::token(source->info.revision);
    const auto gen=++generation;
    const auto input=dry, ambience=room;
    const auto dryHeader=source->info;
    if (thenOpen) thenOpen->phase=ProjectPhase::saving;
    if (thenQuit) thenQuit->phase=QuitPhase::saving;
    busy=true; statusText(tr("正在保存工程…")); update();
    worker=std::jthread([safe=SafePointer<Workbench>(this),gen,input,ambience,target,dryHeader,saved,thenOpen,thenQuit,
                         p=std::move(p)](std::stop_token token) mutable {
        String message;
        fs::path identity;
        bool ok=false;
        try {
            api::detail::checkpoint(token);
            identity=project::normalizedManifestPath(target);
            const auto output=asFile(identity);
            p.dryPath=project::relative(output,input);
            if (ambience!=File()) {
                p.roomPath=project::relative(output,ambience);
                p.roomRevision=project::token(api::inspectWav(nativePath(ambience)).revision);
            }
            const auto exact=api::inspectWav(nativePath(input));
            if (exact.revision!=dryHeader.revision) throw api::detail::Invalid("dry file changed since import");
            project::validateAudio(p,project::resolved(output,p),Source{exact},token);
            project::save(output,p,token);
            message=tr("已保存工程：")+target.getFileName();
            ok=true;
        } catch (const api::detail::Cancelled&) {
            message=tr("已取消保存工程。");
        } catch (const std::exception& e) {
            message=tr("未保存：请用新文件名，并存于音频目录或其上级。") + " · " + String::fromUTF8(e.what());
        }
        MessageManager::callAsync([safe,gen,message,ok,token,identity=std::move(identity),saved,thenOpen,thenQuit] {
            if (!safe || safe->generation!=gen ||
                (thenOpen && !safe->owns(thenOpen,ProjectPhase::saving)) ||
                (thenQuit && !safe->ownsQuit(thenQuit,QuitPhase::saving))) return;
            safe->busy=false;
            const auto current=safe->projectEdits()==saved;
            if (ok && current) {
                safe->activeProject=identity;
                safe->savedEdits=saved;
            }
#if VOXGLEAM_DESKTOP_SMOKE
            if (safe->proofProject) std::cerr << (ok ? "PROJECT_SAVED" : "PROJECT_SAVE_REFUSED") << std::endl;
#endif
            if (thenOpen) {
                if (ok && current && !token.stop_requested() && !safe->hasOpenDraft())
                    safe->loadCheckedProject(thenOpen);
                else safe->finishSwitch(thenOpen,message+" "+tr("未切换工程。"));
            } else if (thenQuit) {
                // project::save returned only after no-overwrite publication.
                // Match this exact edit and still-offline owner before exit.
                const auto ready=ok && current && !token.stop_requested() && safe->offlineQuitScope() &&
                                 !safe->projectSwitch && !safe->chooser && !safe->hasOpenDraft();
                safe->finishQuit(thenQuit,ready ? message : message+" "+tr("未退出。"));
                if (ready) safe->completeWorkbenchQuit();
            } else {
                safe->statusText(message);
                safe->update();
            }
        });
    });
    return true;
}

void Workbench::finishSwitch(const Switch& op, const String& message) {
    if (!op || projectSwitch!=op) return;
    busy=false;
    projectSwitch.reset();
    statusText(message);
    update();
}

void Workbench::openDry(const File& input) {
    if (rackVisible || interactionsLocked()) return;
    if (!wav(input)) { statusText(tr("请选择可读取的 WAV 文件。")); return; }
    if (!source && dry==File() && activeProject.empty() && session==File()) {
        load(input);
        return;
    }
    auto op=std::make_shared<ProjectSwitch>();
    op->selection=input;
    op->original=projectEdits();
    op->replacingDry=true;
    projectSwitch=op;
    inspectProject(op);
}

void Workbench::restoreProject(const File& file) {
    if (rackVisible || interactionsLocked()) return;
    if (!file.hasFileExtension("vgproject")) { statusText(tr("请选择 .vgproject 工程。")); return; }
    auto op=std::make_shared<ProjectSwitch>();
    op->selection=file;
    op->original=projectEdits();
    projectSwitch=op;
    inspectProject(op);
}

void Workbench::inspectProject(const Switch& op) {
    if (!owns(op,ProjectPhase::inspect)) return;
    if (worker.joinable()) worker.join();
    const auto gen=++generation;
    const auto file=op->selection;
    const auto active=activeProject;
    const auto replacingDry=op->replacingDry;
    busy=true; statusText(replacingDry ? tr("正在校验新干声…") : tr("正在校验工程…")); update();
    worker=std::jthread([safe=SafePointer<Workbench>(this),gen,op,file,active,replacingDry](std::stop_token token) {
        std::optional<project::Inspection> checked;
        std::shared_ptr<Source> checkedDry;
        String error;
        bool same=false;
        try {
            if (replacingDry) {
                checkedDry=std::make_shared<Source>(scan(file,token));
            } else {
                checked=project::inspect(file,token);
                same=project::sameManifestPath(active,checked->identity);
            }
        } catch (const api::detail::Cancelled&) {}
        catch (const std::exception& e) {
            error=(replacingDry ? tr("无法打开干声：") : tr("无法打开工程："))+String::fromUTF8(e.what());
        }
        MessageManager::callAsync([safe,gen,op,checked=std::move(checked),checkedDry,error,token,same]() mutable {
            if (!safe || safe->generation!=gen || !safe->owns(op,ProjectPhase::inspect)) return;
            safe->busy=false;
            if (token.stop_requested() || (!checked && !checkedDry) || error.isNotEmpty()) {
#if VOXGLEAM_DESKTOP_SMOKE
                if (safe->proofProject) std::cerr << "PROJECT_OPEN_REFUSED" << std::endl;
#endif
                safe->finishSwitch(op,token.stop_requested() ?
                    (op->replacingDry ? tr("已取消打开干声。") : tr("已取消打开工程。")) : error);
                return;
            }
            if (same) {
                safe->finishSwitch(op,tr("当前工程已打开。"));
                if (auto* top=safe->getTopLevelComponent(); top!=safe.getComponent() && top->isOnDesktop())
                    top->toFront(true);
                return;
            }
            if (safe->projectEdits()!=op->original) {
                safe->finishSwitch(op,tr("当前工程已变化，未切换。")); return;
            }
            if (safe->hasOpenDraft()) {
                // The project format cannot save a distinct D7 draft.
                safe->finishSwitch(op,tr("请先保留或关闭离线草稿，再切换工程。"));
                return;
            }
            op->checked=std::move(checked);
            op->checkedDry=std::move(checkedDry);
            const auto dirty=safe->projectDirty();
            const auto hasPreview=bool(safe->clipsReady) || safe->session!=File() || safe->diagnostics.isObject();
            if (!op->replacingDry && !dirty && !hasPreview) { safe->loadCheckedProject(op); return; }
            const auto offerSave=dirty && safe->canSaveProject();
            op->phase=ProjectPhase::review;
            safe->statusText(tr("等待确认切换。"));
            safe->update();
            auto answer=[safe,op,offerSave](int button) {
                if (safe) safe->chooseSwitch(op,offerSave,button);
            };
#if defined(VOXGLEAM_PROJECT_OPEN_FIXTURE)
            if (safe->reviewForFixture) { safe->reviewForFixture(std::move(answer)); return; }
#endif
            // Use explicit JUCE command IDs. The platform NativeMessageBox
            // fallback can map a dismissal to the last button on Linux.
            auto review=std::make_unique<AlertWindow>(
                op->replacingDry ? tr("替换干声？") : tr("切换工程？"),
                dirty ? tr("当前工程有未保存更改。切换后不会保留当前盲听。")
                      : tr("切换后不会保留当前盲听。"),
                MessageBoxIconType::WarningIcon,safe.getComponent());
            review->addButton(tr("取消"),0,KeyPress(KeyPress::escapeKey),KeyPress(KeyPress::returnKey));
            review->addButton(op->replacingDry ? tr("直接替换") : tr("直接切换"),1);
            if (offerSave)
                review->addButton(op->replacingDry ? tr("保存副本再替换") : tr("保存副本再切换"),2);
            review.release()->enterModalState(true,ModalCallbackFunction::create(std::move(answer)),true);
        });
    });
}

void Workbench::chooseSwitch(const Switch& op, bool offerSave, int button) {
    if (!owns(op,ProjectPhase::review)) return;
    if (projectEdits()!=op->original || hasOpenDraft()) {
        finishSwitch(op,tr("当前工程已变化，未切换。")); return;
    }
    if (button==1) { loadCheckedProject(op); return; }
    if (button==2 && offerSave && canSaveProject() && chooserEpoch!=(std::numeric_limits<std::uint64_t>::max)()) {
        op->phase=ProjectPhase::chooseSave;
#if defined(VOXGLEAM_PROJECT_OPEN_FIXTURE)
        if (saveForFixture) { saveForFixture(op); return; }
#endif
        chooseProject(true,op); return;
    }
    finishSwitch(op,tr("已取消切换。"));
}

void Workbench::loadCheckedProject(const Switch& op) {
    if (!op || projectSwitch!=op || (!op->checked && !op->checkedDry) || rackVisible || busy ||
        (op->phase!=ProjectPhase::inspect && op->phase!=ProjectPhase::review && op->phase!=ProjectPhase::saving)) return;
    if (projectEdits()!=op->original || hasOpenDraft()) {
        finishSwitch(op,tr("当前工程已变化，未切换。")); return;
    }
    if (worker.joinable()) worker.join();
    const auto gen=++generation;
    const auto expected=op->checked;
    const auto checkedDry=op->checkedDry;
    const auto file=op->selection;
    op->phase=ProjectPhase::load;
    busy=true; statusText(checkedDry ? tr("正在确认新干声…") : tr("正在打开工程…")); update();
    worker=std::jthread([safe=SafePointer<Workbench>(this),gen,op,file,expected,checkedDry](std::stop_token token) {
        std::shared_ptr<Source> opened;
        String message;
        try {
            if (checkedDry) {
                api::detail::checkpoint(token);
                if (api::inspectWav(nativePath(file)).revision!=checkedDry->info.revision)
                    throw project::Invalid("WAV changed while opening");
                opened=checkedDry;
            } else {
                const auto now=project::inspect(file,token);
                if (!project::sameInspection(now,*expected)) throw project::Invalid("project changed while opening");
                auto fresh=scan(now.files.dry,token);
                project::validateAudio(now.manifest,now.files,fresh,token);
                if (!project::sameInspection(project::inspect(file,token),now))
                    throw project::Invalid("project changed while reading the waveform");
                opened=std::make_shared<Source>(std::move(fresh));
            }
        } catch (const api::detail::Cancelled&) {}
        catch (const std::exception& e) {
            message=(checkedDry ? tr("无法打开干声：") : tr("无法打开工程："))+String::fromUTF8(e.what());
        }
        MessageManager::callAsync([safe,gen,op,opened,message,token] {
            if (!safe || safe->generation!=gen || !safe->owns(op,ProjectPhase::load)) return;
            const auto apply=opened && !token.stop_requested() && !safe->hasOpenDraft() &&
                             safe->projectEdits()==op->original;
#if VG_MAC_ANALYSIS
            if (apply && !safe->releaseMacOutput()) {
                safe->finishSwitch(op,tr("试听输出尚未断开，未切换工程。")); return;
            }
#endif
            if (apply) safe->rangeUndo.reset(); // A different source or reopened project starts fresh.
            if (apply && op->replacingDry) {
                // Keep the old project and its preview until the replacement commits.
                safe->invalidate();
                safe->activeProject.clear();
                safe->savedEdits.reset();
                safe->dry=op->selection;
                if (safe->room==safe->dry) safe->room=File();
                safe->channel.setSelectedId(0,dontSendNotification);
                safe->source=std::move(*opened);
                safe->start=0;
                safe->end=std::min<uint64_t>(safe->source->info.totalFrames,
                                             uint64_t(safe->source->info.sampleRate)*api::maxSelectionSeconds);
            } else if (apply) {
                const auto& next=*op->checked;
                const auto& p=next.manifest;
                // Preserve the current A/B and output until commit.
                safe->invalidate();
                safe->dry=next.files.dry; safe->room=next.files.room;
                safe->source=std::move(*opened);
                safe->start=p.range.startFrame;
                safe->end=p.range.startFrame+p.range.frameCount;
                safe->goal.setSelectedId(p.goal=="clarity"?2:p.goal=="warmth"?3:1,dontSendNotification);
                safe->channel.setSelectedId(p.channel?static_cast<int>(*p.channel)+1:0,dontSendNotification);
                safe->devices.setSelectedId(0,dontSendNotification);
                safe->loop.setToggleState(false,dontSendNotification);
                safe->previousChoice=p.history;
                safe->parent=File();
                safe->activeProject=next.identity;
                safe->savedEdits=safe->projectEdits();
            }
            safe->finishSwitch(op,apply ? (op->replacingDry ? tr("干声已替换。") : tr("工程已打开。")) :
                               token.stop_requested() ?
                                   (op->replacingDry ? tr("已取消打开干声。") : tr("已取消打开工程。")) :
                               message.isNotEmpty() ? message : tr("当前工程已变化，未切换。"));
#if VOXGLEAM_DESKTOP_SMOKE
            if (safe->proofProject && apply)
                std::cerr << "PROJECT_OPENED " << safe->start << ' ' << safe->end << ' ' << safe->goal.getSelectedId()
                          << " device=" << safe->devices.getSelectedId() << " preview=" << bool(safe->clipsReady) << std::endl;
            else if (safe->proofProject) std::cerr << "PROJECT_OPEN_REFUSED" << std::endl;
#endif
        });
    });
}

class MainWindow final : public DocumentWindow {
public:
#if defined(VOXGLEAM_ENABLE_DESKTOP_STARTUP_GUARD) && VOXGLEAM_ENABLE_DESKTOP_STARTUP_GUARD
    MainWindow() : DocumentWindow(voxgleam::desktop::singleton::desktopTitle, bg, DocumentWindow::allButtons) {
#elif VG_MAC_PRINTED_VOCAL_APP && defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
    MainWindow() : DocumentWindow("VoxGleam Linked Pair Recorder Preview", bg, DocumentWindow::allButtons) {
#elif VG_MAC_PRINTED_VOCAL_APP
    MainWindow() : DocumentWindow("VoxGleam Vocal Pair Test", bg, DocumentWindow::allButtons) {
#elif VG_MAC_RACK_CAPTURE_APP
    MainWindow() : DocumentWindow("VoxGleam Rack Capture Test", bg, DocumentWindow::allButtons) {
#elif VG_MAC_RAW_CAPTURE_APP
    MainWindow() : DocumentWindow("VoxGleam Capture Test", bg, DocumentWindow::allButtons) {
#elif VG_MAC_TIMELINE_ENTRY
    MainWindow() : DocumentWindow("VoxGleam Timeline Preview", bg, DocumentWindow::allButtons) {
#else
    MainWindow() : DocumentWindow("VoxGleam", bg, DocumentWindow::allButtons) {
#endif
        setUsingNativeTitleBar(true);
        setContentOwned(new Workbench, false);
        setResizable(true, true);
        setResizeLimits(880, 490, 1920, 1280);
        centreWithSize(1150, 700);
        setVisible(true);
    }
    Workbench& workbench() const { return *static_cast<Workbench*>(getContentComponent()); }
    void closeButtonPressed() override { JUCEApplication::getInstance()->systemRequestedQuit(); }
};

class App final : public JUCEApplication {
public:
    const String getApplicationName() override {
#if VG_MAC_PRINTED_VOCAL_APP && defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
        return "VoxGleam Linked Pair Recorder Preview";
#elif VG_MAC_PRINTED_VOCAL_APP
        return "VoxGleam Vocal Pair Test";
#elif VG_MAC_RACK_CAPTURE_APP
        return "VoxGleam Rack Capture Test";
#elif VG_MAC_RAW_CAPTURE_APP
        return "VoxGleam Capture Test";
#elif VG_MAC_TIMELINE_ENTRY
        return "VoxGleam Timeline Preview";
#else
        return "VoxGleam";
#endif
    }
    const String getApplicationVersion() override { return "0.1.0"; }
#if defined(VOXGLEAM_ENABLE_DESKTOP_STARTUP_GUARD) && VOXGLEAM_ENABLE_DESKTOP_STARTUP_GUARD
    // Returning false would enable JUCE's lock/broadcast of command-line
    // payloads before initialise. The outer native guard is the only gate.
    bool moreThanOneInstanceAllowed() override { return true; }
    // Finder/Apple Events can call this independently of the JUCE gate.
    // Reject document/URL payloads: this experiment is activation-only.
    void anotherInstanceStarted(const String&) override {}
#endif
    void initialise(const String&) override {
#if !VG_MAC_TIMELINE_ENTRY || VOXGLEAM_DESKTOP_SMOKE
        const auto args = getCommandLineParameterArray();
        const auto cwd = File::getCurrentWorkingDirectory();
#endif
#if VOXGLEAM_DESKTOP_SMOKE
        // Decode an explicitly supplied fixture without constructing the
        // Workbench, selecting an endpoint or touching audio output.
        if (args.size()==2 && args[0]=="--backing-codec-preview-smoke") {
            try {
                const auto result=voxgleam::desktop::readDesktopBackingPreview(nativePath(cwd.getChildFile(args[1])));
                const auto left=std::max_element(result.left.begin(),result.left.end(),
                    [](auto a,auto b) {return a.high<b.high;})->high;
                const auto right=std::min_element(result.right.begin(),result.right.end(),
                    [](auto a,auto b) {return a.low<b.low;})->low;
                std::cerr<<"BACKING_CODEC "<<result.info.sampleRate<<" "<<result.info.channels<<" "
                         <<result.info.totalFrames<<" "<<left<<" "<<right<<std::endl;
            } catch (const std::exception&) {
                std::cerr<<"BACKING_CODEC_REJECTED"<<std::endl;
                setApplicationReturnValue(1);
            }
            quit();
            return;
        }
#endif
        window = std::make_unique<MainWindow>();
#if VOXGLEAM_DESKTOP_SMOKE
        if (args.size() == 2 && (args[0]=="--rack-roundtrip-smoke" || args[0]=="--rack-occupied-roundtrip-smoke")) {
            window->workbench().smokeRack(cwd.getChildFile(args[1]),args[0]=="--rack-occupied-roundtrip-smoke",true);
            return;
        }
        if (args.size() == 2 && (args[0]=="--rack-smoke" || args[0]=="--rack-occupied-smoke")) {
            window->workbench().smokeRack(cwd.getChildFile(args[1]),args[0]=="--rack-occupied-smoke");
            return;
        }
        if (args.size() == 3 && args[0] == "--project-save-smoke") {
            window->workbench().smokeSave(cwd.getChildFile(args[1]), cwd.getChildFile(args[2]));
            return;
        }
        if (args.size() == 2 && args[0] == "--project-open-smoke") {
            window->workbench().smokeOpen(cwd.getChildFile(args[1]));
            return;
        }
        if (args.size() == 3 && args[0] == "--draft-smoke") {
            window->workbench().smokeDraft(cwd.getChildFile(args[1]),cwd.getChildFile(args[2]));
            return;
        }
        if (args.size() == 3 && args[0] == "--smoke") {
            window->workbench().smoke(cwd.getChildFile(args[1]), cwd.getChildFile(args[2]));
            return;
        }
#endif
#if !VG_MAC_TIMELINE_ENTRY
        if (args.size() == 1) window->workbench().openLocalFile(cwd.getChildFile(args[0]));
#endif
    }
    void systemRequestedQuit() override {
        if (window) { window->workbench().requestWorkbenchQuit(); return; }
        JUCEApplication::systemRequestedQuit();
    }
    void shutdown() override { window.reset(); }
private:
    std::unique_ptr<MainWindow> window;
};
}
#if defined(VOXGLEAM_ENABLE_DESKTOP_STARTUP_GUARD) && VOXGLEAM_ENABLE_DESKTOP_STARTUP_GUARD
// Retain the pinned JUCE platform entry signatures, but claim BEFORE
// JUCE::main: initialiseApp itself fetches the command line before calling
// App::initialise. A refused launch never crosses that framework boundary.
JUCE_BEGIN_IGNORE_WARNINGS_GCC_LIKE ("-Wmissing-prototypes")
JUCE_CREATE_APPLICATION_DEFINE(desktop::App)
JUCE_MAIN_FUNCTION
{
    using namespace voxgleam::desktop::singleton;
    return guardedMain(desktopScope,[&] {
        juce::JUCEApplicationBase::createInstance=&juce_CreateApplication;
        return juce::JUCEApplicationBase::main(JUCE_MAIN_FUNCTION_ARGS);
    });
}
JUCE_END_IGNORE_WARNINGS_GCC_LIKE
#else
START_JUCE_APPLICATION(desktop::App)
#endif
