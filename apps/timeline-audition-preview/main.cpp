// SPDX-License-Identifier: MIT
// This translation unit belongs only to the separate output-only application.
#include "apps/desktop/mac_timeline_project_bootstrap.hpp"
#include "apps/desktop/timeline_project_entry_dialog.hpp"
#include "apps/desktop/timeline_mac_output_inventory.hpp"
#include "apps/timeline-audition-preview/workbench.hpp"
#include "apps/timeline-audition-preview/mac_visibility.hpp"

namespace voxgleam::desktop::timeline_audition_preview {
namespace boot=mac_timeline_project_bootstrap;
namespace entry=timeline_project_entry;
using Workspace=boot::product::Workspace;
using ExactVisit=Visit<mac::CoreAudioOutput>;
using Queue=boot::Worker::Queue;

using MountedWorkbench=Workbench<Workspace,ExactVisit>;

class Launcher final : public juce::Component,private juce::Timer {
public:
    explicit Launcher(std::function<void()> quit):exit_(std::move(quit)) {
        open_.setButtonText(tr("剪辑工作区"));retry_.setButtonText(tr("重试释放输出"));
        open_.onClick=[this]{openEntry();};retry_.onClick=[this]{retryRequested_=true;tick();};
        addAndMakeVisible(open_);addAndMakeVisible(retry_);addAndMakeVisible(status_);
        redraw();setSize(530,166);
    }
    ~Launcher() override {
        stopTimer();
        if(dialog_)dialog_->retire();
        if(visit_)visit_->retire();
        visibility_.reset();
        // Normal quit has already proved exact drain. Unit's destructor
        // never releases a still-admitted slot on forced process shutdown.
    }
    void requestQuit() {
        quitting_=true;
        closeEntry();
        tick();
    }
    void resized() override {
        auto area=getLocalBounds().reduced(14);
        auto row=area.removeFromTop(44);
        open_.setBounds(row.removeFromLeft(178).reduced(3));
        retry_.setBounds(row.removeFromLeft(168).reduced(3));
        status_.setBounds(area.reduced(3));
    }
private:
    void openEntry() {
        if(dialog_ || visit_ || quitting_)return;
        const auto life=SafePointer<Launcher>(this);
        try {
            dialog_=std::make_unique<entry::Window>(entry::Window::Ports{
                [life]()->Queue {
                    if(!life || !life->dialog_ || life->visit_ || life->quitting_)return {};
                    if(!life->worker_)life->worker_=std::make_unique<boot::Worker>();
                    return life->worker_->queue();
                },
                [](auto action,std::stop_token stop){return boot::run(action,stop);},
                [life](const auto& project)->entry::Window::Page {
                    return life?life->mount(project):entry::Window::Page{};
                }
            },juce::Colour(0xff22252a));
            const auto exact=SafePointer<entry::Window>(dialog_.get());
            dialog_->setResizeLimits(750,572,1500,1000);
            dialog_->centreAroundComponent(this,1010,690);
            dialog_->enterModalState(true,juce::ModalCallbackFunction::create([life,exact](int) {
                if(life && exact && exact.getComponent()==life->dialog_.get())life->closeEntry();
            }),false);
        } catch(...) {closeEntry();}
        redraw();
    }
    [[nodiscard]] entry::Window::Page mount(const boot::base::Project& project) {
        if(!worker_ || !dialog_ || !dialog_->isShowing() || visit_ || quitting_ ||
           through_==std::numeric_limits<Id>::max())return {};
        auto bridge=std::make_shared<std::weak_ptr<ExactVisit>>();
        auto workspace=boot::mount(project,*worker_,[bridge] {
            const auto one=bridge->lock();return one?one->beginMutation():std::shared_ptr<void>{};
        });
        if(!workspace)return {};
        auto services=workspace->audition();
        auto candidate=ExactVisit::make(++through_,std::move(services.project),std::move(services.worker),
            graph::nativeOutputInventory,[](mac::Acquire acquire) {
                return std::make_shared<mac::CoreAudioOutput>([] {return std::make_unique<mac::CoreAudioSdk>();},
                                                             std::move(acquire));
            });
        if(!candidate)return {};
        *bridge=candidate; // publish once before allowing any UI gestures
        const auto once=std::make_shared<VisibilityFence>(
            [safe=SafePointer<Launcher>(this),dialog=SafePointer<entry::Window>(dialog_.get()),
             weak=std::weak_ptr<ExactVisit>(candidate)] {
                auto exact=weak.lock();
                if(!exact)return;
                // AppKit and JUCE callbacks revoke exact packet admission now.
                // Closing the modal later is only a presentation detail.
                exact->retire();
                juce::MessageManager::callAsync([safe,dialog] {
                    if(safe && dialog && safe->dialog_.get()==dialog.getComponent())safe->closeEntry();
                });
            });
        auto visibility=WindowVisibility::watch(*dialog_,once);
        if(!visibility || candidate->retired())return {};
        auto page=std::make_unique<MountedWorkbench>(std::move(workspace),candidate,worker_->queue(),
                                              std::move(services.exportWet));
        const auto safe=SafePointer<MountedWorkbench>(page.get());
        if(!worker_->queue()([candidate]{(void)candidate->enter();}))return {};
        visit_=std::move(candidate);
        visibility_=std::move(visibility);
        shown_=safe;
        startTimer(100);
        return {std::move(page),[safe]{if(safe)safe->retire();}};
    }
    void closeEntry() {
        if(dialog_) {
            auto closed=std::move(dialog_);
            closed->retire(); // deny before closing modal or dropping its workspace
            visibility_.reset();
            closed->exitModalState(0);closed.reset();
        }
        shown_=nullptr;
        if(visit_){visit_->retire();startTimer(100);}
        redraw();
    }
    void redraw() {
        open_.setEnabled(!visit_ && !dialog_ && !quitting_);
        retry_.setEnabled(visit_ && visit_->retired() && !visit_->settled() && releaseAttempted_);
        status_.setText(tr(visit_ && visit_->retired()?
            (releaseAttempted_?"旧输出仍未确认释放。必要时可重试。":"正在释放本次试听输出…"):
            "使用本机登记的湿轨剪辑。只有明确选择输出并按播放才发声。"),juce::dontSendNotification);
    }
    void timerCallback() override {tick();}
    void tick() {
        if(shown_)shown_->refresh();
        if(visit_ && visit_->retired() && visit_->settled()) {
            visit_.reset();retryRequested_=releaseAttempted_=false;
        }
        if(!visit_) {
            stopTimer();redraw();
            if(quitting_ && exit_)exit_();
            return;
        }
        if(!outstanding_ && worker_) {
            const auto exact=visit_;
            const bool retry=retryRequested_;
            outstanding_=worker_->queue()([safe=SafePointer<Launcher>(this),exact,retry] {
                exact->service(retry);
                juce::MessageManager::callAsync([safe,exact] {
                    if(safe) {
                        safe->outstanding_=false;
                        if(safe->visit_==exact && exact->retired() && !exact->settled())
                            safe->releaseAttempted_=true;
                    }
                });
            });
            if(outstanding_)retryRequested_=false;
        }
        redraw();
    }
    const std::function<void()> exit_;
    std::unique_ptr<boot::Worker> worker_;
    std::shared_ptr<ExactVisit> visit_;
    std::unique_ptr<entry::Window> dialog_;
    std::unique_ptr<WindowVisibility> visibility_;
    SafePointer<MountedWorkbench> shown_;
    juce::TextButton open_,retry_;
    juce::Label status_;
    Id through_{};
    bool quitting_{},outstanding_{},retryRequested_{},releaseAttempted_{};
};

class App final : public juce::JUCEApplication {
    class Window final : public juce::DocumentWindow {
    public:
        explicit Window(App& app):DocumentWindow("VoxGleam Timeline Audition Preview",
                    juce::Colour(0xff22252a),juce::DocumentWindow::closeButton),app_(app) {}
        void closeButtonPressed() override {app_.systemRequestedQuit();}
    private: App& app_;
    };
public:
    const juce::String getApplicationName() override{return "VoxGleam Timeline Audition Preview";}
    const juce::String getApplicationVersion() override{return "0.1.0";}
    bool moreThanOneInstanceAllowed() override{return false;}
    void initialise(const juce::String&) override {
        window_=std::make_unique<Window>(*this);
        window_->setUsingNativeTitleBar(true);
        window_->setContentOwned(new Launcher([this]{quit();}),true);
        window_->centreWithSize(530,166);
        window_->setVisible(true);
    }
    void systemRequestedQuit() override {
        if(window_)static_cast<Launcher*>(window_->getContentComponent())->requestQuit();
    }
    void shutdown() override {window_.reset();}
private:
    std::unique_ptr<Window> window_;
};
}
START_JUCE_APPLICATION(voxgleam::desktop::timeline_audition_preview::App)
