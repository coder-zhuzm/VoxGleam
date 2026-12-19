#pragma once
#include "apps/desktop/mac_raw_capture_workspace.hpp"
#include "apps/desktop/scene_workspace.hpp"
#include <optional>

namespace desktop::mac_capture_app {

// The combined test profile's Classic rack is deliberately non-live; no
// device/monitoring workspace is instantiated here. It must surrender both
// exact classic reader workers separately from the Workbench's real Analysis
// output close. Neither a disconnected label nor an idle meter is evidence.
class RackCaptureWorkspace final : public gui::Component,private gui::Timer {
public:
    using State=voxgleam::rack::PanelState;
    using Dirty=std::function<bool(const RackWithScenes&,bool quitting)>;

#if defined(__APPLE__) && defined(VOXGLEAM_BUILD_MAC_RACK_CAPTURE_APP) && VOXGLEAM_BUILD_MAC_RACK_CAPTURE_APP
    RackCaptureWorkspace()
        :classic_(rackScene::TransportBinding::noInAppTransportsInThisBuild),
#if defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE
         dirty_(&classicDirty),raw_(/*offerSavedPathCopy=*/true,[this]{ return stoppedVocalPrint(); }),
         vocalPair_(true) { setup(); }
#else
         dirty_(&classicDirty),raw_(/*offerSavedPathCopy=*/true) { setup(); }
#endif
#endif
    RackCaptureWorkspace(RackPanel::Readers readers,Dirty dirty,std::unique_ptr<Backend> backend,
                         InspectFolder check,bool nativeDialogs=false)
        :classic_(rackScene::TransportBinding::noInAppTransportsInThisBuild,std::move(readers)),
         dirty_(std::move(dirty)),raw_(std::move(backend),std::move(check),nativeDialogs,/*offerSavedPathCopy=*/true) { setup(); }
    ~RackCaptureWorkspace() override {stopTimer();}

    std::function<bool()> analysisReleased;
    std::function<void(const gui::String&)> onBlocked;
    std::function<void(State)> onStateChanged;
    [[nodiscard]] bool allowsAnalysis() const noexcept {
        return front_==Front::away && !classic_.isEnabled() && raw_.allowsAnalysis() &&
            (!entered_ || (ticket_ && classic_.readersDrained(*ticket_)));
    }
    [[nodiscard]] bool armEnabled() const noexcept { return false; } // never a live rack
    [[nodiscard]] State state() const noexcept {
        return allowsAnalysis()?State::disconnected:front_==Front::classic?classic_.state():State::occupied;
    }

    [[nodiscard]] bool enteredRack(bool outputClosed) {
        if (!outputClosed || !allowsAnalysis() || !hasAnalysisRelease()) return false;
        entered_=true;
        resumeClassic();
        return true;
    }
    void requestAnalysis(Completion done) { requestExit(Next::analysis,std::move(done)); }
    void requestQuit(Completion done) { requestExit(Next::quit,std::move(done)); }
    void resized() override {
        auto r=getLocalBounds().reduced(8,3);
        auto top=r.removeFromTop(34);
        classicTab_.setBounds(top.removeFromLeft(110).reduced(3,2));
        captureTab_.setBounds(top.removeFromLeft(106).reduced(3,2));
        if (stay_.isVisible()) stay_.setBounds(top.removeFromRight(102).reduced(3,2));
        note_.setBounds(top.reduced(5,2));
        classic_.setBounds(r);
        raw_.setBounds(r);
    }

private:
    enum class Front { away,classic,capture };
    enum class Next { idle,capture,confirmCapture,stay,analysis,quit };
#if defined(__APPLE__) && defined(VOXGLEAM_BUILD_MAC_RACK_CAPTURE_APP) && VOXGLEAM_BUILD_MAC_RACK_CAPTURE_APP
    static bool classicDirty(const RackWithScenes& rack,bool quitting) {
        return !rack.mayLeaveDrafts(quitting);
    }
#endif
#if defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE
    [[nodiscard]] std::optional<voxgleam::recording::mac_printed_vocal::Settings> stoppedVocalPrint() {
        if (front_==Front::capture && !classic_.isEnabled() && ticket_ &&
            classic_.readersDrained(*ticket_) && hasAnalysisRelease() && !mustKeepClassic(false)) {
            const auto& active=classic_.sceneControls().sceneBank().snapshot().current;
            if (auto settings=voxgleam::recording::mac_printed_vocal::Settings::fromScene(active)) return settings;
        }
        raw_.explainVocalPrintBlocked();
        return {};
    }
#endif
    void setup() {
        addChildComponent(classic_);
        addChildComponent(raw_);
        for (auto* child:{&classicTab_,&captureTab_,&stay_}) addAndMakeVisible(child);
        addAndMakeVisible(note_);
        classicTab_.setComponentID("mac.rackcapture.classic");
        captureTab_.setComponentID("mac.rackcapture.capture");
        stay_.setComponentID("mac.rackcapture.stay");
        note_.setComponentID("mac.rackcapture.note");
        note_.setMinimumHorizontalScale(.82f);
        classicTab_.setToggleable(true);
        captureTab_.setToggleable(true);
        captureTab_.setTitle(t("切到录音页，不采集声音"));
        stay_.setTitle(t("留在当前机架；不会重新开始读设备或导入伴奏"));
        captureTab_.onClick=[this]{requestCapture();};
        classicTab_.onClick=[this] {
            if (front_==Front::capture) {
                raw_.requestAnalysis([self=SafePointer<RackCaptureWorkspace>(this)] {
                    if (self && self->raw_.allowsAnalysis()) self->resumeClassic();
                });
            }
        };
        stay_.onClick=[this] {
            if (front_!=Front::classic || pending_==Next::idle) return;
            transition_= {};
            pending_=Next::stay;
            progress(false);
        };
        // This is what RawCapture uses immediately before each unique
        // transport lease, not a boolean installed at construction.
        raw_.analysisReleased=[this]{
            return front_==Front::capture && !classic_.isEnabled() && ticket_ &&
                classic_.readersDrained(*ticket_) && hasAnalysisRelease();
        };
        classic_.onStateChanged=[this](State state){if(onStateChanged) onStateChanged(state);};
        refresh();
    }
    [[nodiscard]] bool hasAnalysisRelease() const noexcept try {
        return analysisReleased && analysisReleased();
    } catch (...) {return false;}
    [[nodiscard]] bool mustKeepClassic(bool quitting) const noexcept try {
        return !dirty_ || dirty_(classic_,quitting); // owner participation required
    } catch (...) {return true;}
    void blocked(bool quitting) {
        const auto text=quitting?t("请先保存机架草稿和场景备份，再退出。"):
            t("请先保存或还原机架草稿，完成或取消场景操作后再切换。");
        setNote(text);
        if (onBlocked) onBlocked(text);
    }
    void setNote(const gui::String& text) {
        note_.setText(text,gui::dontSendNotification);
        note_.setTooltip(text);
    }
    void resumeClassic() {
        stopTimer();
        pending_=Next::idle;
        transition_={};
        ticket_.reset(); // never carried into a later Capture visit
        front_=Front::classic;
        setNote(t("机架为停止态配置，不开启监听或推流。"));
        refresh();
    }
    void requestCapture() {
        if (front_!=Front::classic || (pending_!=Next::idle && pending_!=Next::confirmCapture)) return;
        if (mustKeepClassic(false)) {blocked(false);return;}
        if (!hasAnalysisRelease()) {setNote(t("尚未确认试听输出关闭，不能进入录音。"));return;}
        if (pending_==Next::confirmCapture) {
            progress(true);
            return;
        }
        drainClassic(Next::capture,{});
        progress(true); // the user's gesture is still current in this call only
    }
    void drainClassic(Next next,Completion done) {
        pending_=next;
        transition_=std::move(done);
        classic_.setEnabled(false); // keep the page mounted and its editable values intact
        if (!ticket_) ticket_=classic_.requestReaderDrain();
        refresh();
    }
    void requestExit(Next next,Completion done) {
        if (!done || (pending_==Next::quit && next!=Next::quit)) return;
        const bool quitting=next==Next::quit;
        if (mustKeepClassic(quitting)) {blocked(quitting);return;}
        if (front_==Front::away) {if(allowsAnalysis()) done();return;}
        if (front_==Front::capture) {
            auto after=[self=SafePointer<RackCaptureWorkspace>(this),next,done=std::move(done)]() mutable {
                if (!self || !self->raw_.allowsAnalysis()) return;
                if (self->mustKeepClassic(next==Next::quit)) {
                    self->resumeClassic();
                    self->blocked(next==Next::quit);
                    return;
                }
                // The exact classic reader receipt is still fenced: Classic
                // could not start a reader at any point during Capture.
                if (!self->ticket_ || !self->classic_.readersDrained(*self->ticket_)) return;
                self->finishExit(std::move(done));
            };
            if(quitting) raw_.requestQuit(std::move(after));
            else raw_.requestAnalysis(std::move(after));
            return;
        }
        drainClassic(next,std::move(done));
        progress(false);
    }
    void progress(bool explicitCurrentCaptureClick) {
        if (pending_==Next::idle) return;
        if (!ticket_ || !classic_.readersDrained(*ticket_)) {
            setNote(t("正在等待机架读线程退出。不会开启录音。"));
            startTimerHz(12);
            return;
        }
        stopTimer();
        if (pending_==Next::stay) {resumeClassic();return;}
        if (mustKeepClassic(pending_==Next::quit)) {
            const bool quitting=pending_==Next::quit;
            resumeClassic();blocked(quitting);return;
        }
        if (pending_==Next::capture || pending_==Next::confirmCapture) {
            if (!explicitCurrentCaptureClick) {
                pending_=Next::confirmCapture;
                setNote(t("机架读取已结束。再次点击「录音」进入；不会自动采集。"));
                refresh();
                return;
            }
            if (!hasAnalysisRelease()) {
                resumeClassic();
                setNote(t("试听输出未确认关闭。请重新切换录音页。"));
                return;
            }
            front_=Front::capture;
            pending_=Next::idle;
            if (!raw_.enteredRack(raw_.analysisReleased())) {
                resumeClassic();
                setNote(t("录音页未取得独占条件，仍在机架。"));
                return;
            }
            setNote(t(vocalPair_?"干湿双轨试装 · 不播放、不监听。":"仅录制干声 · 不播放、不监听。"));
            refresh();
            return;
        }
        finishExit(std::exchange(transition_,{}));
    }
    void finishExit(Completion done) {
        if (!done || !raw_.allowsAnalysis() || !ticket_ || !classic_.readersDrained(*ticket_)) return;
        stopTimer();
        pending_=Next::idle;
        front_=Front::away;
        refresh();
        if (allowsAnalysis()) done(); // last action: can destroy this view
    }
    void timerCallback() override {progress(false);}
    void refresh() {
        const bool classicFront=front_==Front::classic;
        const bool captureFront=front_==Front::capture;
        classic_.setEnabled(classicFront && pending_==Next::idle);
        classic_.setVisible(classicFront);
        raw_.setVisible(captureFront);
        classicTab_.setToggleState(classicFront,gui::dontSendNotification);
        captureTab_.setToggleState(captureFront,gui::dontSendNotification);
        classicTab_.setEnabled(captureFront);
        captureTab_.setEnabled(classicFront && (pending_==Next::idle || pending_==Next::confirmCapture));
        stay_.setVisible(classicFront && pending_!=Next::idle && pending_!=Next::stay);
        resized();
    }

    RackWithScenes classic_;
    Dirty dirty_;
    Workspace raw_;
    gui::TextButton classicTab_{t("机架工作台")},captureTab_{t("录音")},stay_{t("留在机架")};
    gui::Label note_;
    std::optional<RackWithScenes::ReaderDrain> ticket_;
    Completion transition_;
    Front front_{Front::away};
    Next pending_{Next::idle};
    bool entered_{},vocalPair_{};
};
}
