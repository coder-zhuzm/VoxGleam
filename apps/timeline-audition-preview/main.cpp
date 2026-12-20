// SPDX-License-Identifier: MIT
// This translation unit belongs only to the separate output-only application.
#include "apps/desktop/mac_timeline_project_bootstrap.hpp"
#include "apps/desktop/timeline_project_entry_dialog.hpp"
#include "apps/desktop/timeline_workbench_audition_ports.hpp"
#include "apps/desktop/timeline_mac_output_inventory.hpp"
#include "apps/desktop/timeline_mac_output_chooser.hpp"
#include "apps/timeline-audition-preview/visit.hpp"
#include "apps/timeline-audition-preview/mac_visibility.hpp"

namespace voxgleam::desktop::timeline_audition_preview {
namespace boot=mac_timeline_project_bootstrap;
namespace entry=timeline_project_entry;
namespace controls=timeline_workbench_audition;
using Workspace=boot::product::Workspace;
using ExactVisit=Visit<mac::CoreAudioOutput>;
using Queue=boot::Worker::Queue;
static juce::String tr(const char* s){return juce::String::fromUTF8(s);}

[[nodiscard]] static std::optional<audition::Frame> frame(const juce::String& field) {
    return timeline_clip_edit::frame(field.toStdString());
}

class Workbench final : public juce::Component {
public:
    Workbench(std::unique_ptr<Workspace> editor,std::shared_ptr<ExactVisit> visit,Queue queue,ExactVisit::ExportWorker exportWorker)
        :editor_(std::move(editor)),visit_(std::move(visit)),queue_(std::move(queue)),
         exportWorker_(std::move(exportWorker)),
         audition_(controls::controls(visit_->owner(),queue_,[safe=SafePointer<Workbench>(this)] {
             if(safe)safe->refresh();
         })),
         output_(graph::OutputChooser::Host{
             [visit=visit_,queue=queue_](graph::Review event,std::stop_token stop,graph::OutputChooser::Reviewed done) {
                 return queue([visit,event,stop,done=std::move(done)] {
                     if(!stop.stop_requested() && done)done(visit->review(event,stop));
                 });
             },
             [visit=visit_,queue=queue_](graph::RowKey key,std::stop_token stop,graph::OutputChooser::Chosen done) {
                 return queue([visit,key,stop,done=std::move(done)] {
                     if(!stop.stop_requested() && done)done(visit->chooseOutput(key));
                 });
             },
             [visit=visit_,queue=queue_]{(void)queue([visit]{visit->dismissOutput();});}
         }) {
        startTitle_.setText(tr("起始帧（含）"),juce::dontSendNotification);
        endTitle_.setText(tr("结束帧（不含）"),juce::dontSendNotification);
        first_.setComponentID("timeline.preview.absolute-start");last_.setComponentID("timeline.preview.absolute-end");
        first_.setInputRestrictions(20,"0123456789");last_.setInputRestrictions(20,"0123456789");
        choose_.setButtonText(tr("选定试听区间"));choose_.setComponentID("timeline.preview.choose");
        choose_.onClick=[this]{changeRange();};
        saveWet_.setButtonText(tr("另存湿声选区…")); saveWet_.setComponentID("timeline.preview.save-wet");
        cancelWet_.setButtonText(tr("取消另存")); cancelWet_.setComponentID("timeline.preview.cancel-wet");
        exportStatus_.setComponentID("timeline.preview.save-status");
        saveWet_.onClick=[this]{beginExport();}; cancelWet_.onClick=[this]{cancelExport();};
        noteExport("按上方输入的起止帧另存，可超过 180 秒，无需试听。");
        addAndMakeVisible(*editor_);addAndMakeVisible(audition_);addAndMakeVisible(output_);
        for(auto* component:std::initializer_list<juce::Component*>{
            &startTitle_,&endTitle_,&first_,&last_,&choose_,&status_,&saveWet_,&cancelWet_,&exportStatus_})addAndMakeVisible(*component);
        refresh();
    }
    ~Workbench() override {retire();}
    void retire() noexcept {
        if(closed_)return;
        closed_=true;
        visit_->retire();
        exportPicker_.reset();exportPending_.reset();
        audition_.retire();
        output_.retire();
        editor_->retire();
    }
    void visibilityChanged() override {
        if(!isShowing() && hasShown_)retire();
        else if(isShowing())hasShown_=true;
    }
    void resized() override {
        auto area=getLocalBounds().reduced(6);
        audition_.setBounds(area.removeFromBottom(controls::a::Controls::preferredHeight));
        auto exportRow=area.removeFromBottom(32).reduced(5,1);
        saveWet_.setBounds(exportRow.removeFromLeft(132).reduced(3,0));
        cancelWet_.setBounds(exportRow.removeFromLeft(96).reduced(3,0));
        exportStatus_.setBounds(exportRow);
        auto row=area.removeFromBottom(58).reduced(5,2);
        auto labels=row.removeFromTop(20);
        startTitle_.setBounds(labels.removeFromLeft(160));
        endTitle_.setBounds(labels.removeFromLeft(160));
        first_.setBounds(row.removeFromLeft(160).reduced(3,0));
        last_.setBounds(row.removeFromLeft(160).reduced(3,0));
        choose_.setBounds(row.removeFromLeft(132).reduced(3,0));
        status_.setBounds(row);
        output_.setBounds(area.removeFromBottom(graph::OutputChooser::preferredHeight));
        editor_->setBounds(area);
    }
    void refresh() {
        if(closed_)return;
        const auto shown=visit_->project();
        if(shown!=displayed_) {
            displayed_=shown;
            first_.setText(shown.extent.valid()?number(shown.extent.begin):juce::String{},false);
            const auto stop=shown.extent.valid()&&shown.rate?
                shown.extent.begin+std::min<audition::Frame>(shown.extent.end-shown.extent.begin,30u*shown.rate):0;
            last_.setText(shown.extent.valid()?number(stop):juce::String{},false);
            say(shown.extent.valid()?"选择帧区间，准备后再播放。":"请先打开或新建有片段的剪辑工程。");
        }
        const bool idle=!exportPending_;
        const bool rangeReady=idle && !queued_ && isShowing() && !visit_->retired() &&
                              shown.extent.valid() && (shown.rate==44100 || shown.rate==48000);
        choose_.setEnabled(rangeReady);saveWet_.setEnabled(rangeReady && bool(exportWorker_));
        cancelWet_.setEnabled(exportPending_ && !exportPending_->stop.stop_requested());
        first_.setEnabled(idle);last_.setEnabled(idle);output_.setEnabled(idle);audition_.setEnabled(idle);
        audition_.refresh();
    }
private:
    static juce::String number(audition::Frame f){return juce::String(static_cast<juce::uint64>(f));}
    void say(const char* s){status_.setText(tr(s),juce::dontSendNotification);}
    void changeRange() {
        if(closed_ || exportPending_ || !isShowing() || queued_ || serial_==std::numeric_limits<Id>::max())return;
        const auto begin=frame(first_.getText()),stop=frame(last_.getText());
        if(!begin || !stop || *begin>=*stop){say("输入有效的起止帧。");return;}
        const audition::Choose exact{displayed_,{*begin,*stop},++serial_};
        queued_=true;
        if(!queue_([safe=SafePointer<Workbench>(this),visit=visit_,exact] {
            const auto chosen=visit->chooseRange(exact);
            juce::MessageManager::callAsync([safe,chosen] {
                if(!safe || safe->closed_)return;
                safe->queued_=false;safe->refresh();
                safe->say(chosen?"已选定区间。":"工程已变或选区无效，未使用该区间。");
            });
        })) {queued_=false;say("剪辑工作器暂不可用。");}
        refresh();
    }
    void noteExport(const char* s){exportStatus_.setText(tr(s),juce::dontSendNotification);}
    void beginExport() noexcept try {
        if(closed_ || !isShowing() || exportPending_ || queued_ || !exportWorker_)return;
        const auto playing=visit_->owner()->projection().transport;
        if(playing && playing->state==controls::a::TransportState::playing) {
            noteExport("请暂停试听后再另存。");return;
        }
        const auto begin=frame(first_.getText()),end=frame(last_.getText());
        if(!begin || !end || *begin>=*end){noteExport("请输入有效的湿声起止帧。");return;}
        const auto ticket=visit_->beginExport(displayed_,{*begin,*end});
        if(!ticket){noteExport("工程已变、正忙或区间超出 WAV 上限。");return;}
        exportPending_=ticket;
        exportPicker_=std::make_unique<juce::FileChooser>(tr("另存剪辑湿声为新的立体声 WAV"),juce::File{},"*.wav",true);
        exportPicker_->launchAsync(juce::FileBrowserComponent::saveMode|juce::FileBrowserComponent::canSelectFiles,
            [safe=SafePointer<Workbench>(this),ticket=*ticket](const juce::FileChooser& picker) {
                if(!safe || safe->exportPicker_.get()!=&picker || safe->exportPending_!=ticket)return;
                const auto selected=picker.getResult();
                std::shared_ptr<const wet_export::Picked> approved;
                if(safe->isShowing() && !safe->closed_ && !safe->visit_->retired() && selected!=juce::File{}) try {
                    approved=wet_export::Picked::pin(ticket.window.selection,
                        wet_export::fs::path(selected.getFullPathName().toRawUTF8()),true,ticket.stop);
                } catch(...) {}
                juce::MessageManager::callAsync([safe,ticket,approved,chosen=selected!=juce::File{}] {
                    if(safe)safe->destinationPicked(ticket,approved,chosen);
                });
            });
        noteExport("请选择本机私有文件夹中的新 WAV。");refresh();
    } catch(...) {
        if(exportPending_)finishExport(*exportPending_,wet_export::S::failed,false);
        noteExport("无法打开湿声另存选择器。");
    }
    void cancelExport() {
        if(!exportPending_)return;
        const auto exact=*exportPending_;
        visit_->cancelExport(exact);
        if(exportPicker_)finishExport(exact,wet_export::S::cancelled,false);
        else {noteExport("正在取消另存…");refresh();}
    }
    void destinationPicked(const ExactVisit::ExportTicket& ticket,
                           std::shared_ptr<const wet_export::Picked> picked,bool chosen) noexcept try {
        if(closed_ || visit_->retired() || !isShowing() || !exportPicker_ || exportPending_!=ticket)return;
        exportPicker_.reset();
        if(!picked || ticket.stop.stop_requested()) {
            finishExport(ticket,chosen?wet_export::S::invalidDestination:wet_export::S::cancelled,false);return;
        }
        if(!queue_([safe=SafePointer<Workbench>(this),visit=visit_,worker=exportWorker_,ticket,picked] {
            const auto result=visit->saveWet(ticket,worker,picked);
            const auto status=result.result.status;
            const auto& file=result.result.file;
            const bool exact=file && file->path==picked->metadata().path && file->sampleRate==ticket.project.rate &&
                file->startFrame==ticket.window.extent.begin && file->frames==ticket.window.extent.end-ticket.window.extent.begin;
            juce::MessageManager::callAsync([safe,ticket,status,exact] {
                if(safe)safe->finishExport(ticket,status,exact);
            });
        })) {finishExport(ticket,wet_export::S::failed,false);return;}
        noteExport("正在另存选区湿声，不加入干声或伴奏…");
    } catch(...) {finishExport(ticket,wet_export::S::failed,false);}
    void finishExport(ExactVisit::ExportTicket ticket,wet_export::S status,bool exact) {
        if(closed_ || visit_->retired() || !isShowing() || exportPending_!=ticket)return;
        visit_->cancelExport(ticket);exportPicker_.reset();exportPending_.reset();
        using enum wet_export::S;
        switch(status) {
            case saved: noteExport(exact?"选区湿声已另存。":"未能确认另存结果，请检查所选目录。");break;
            case cancelled:case stale: noteExport("已取消或工程已变化，未另存。");break;
            case alreadyExists: noteExport("文件已存在，没有覆盖。");break;
            case invalidDestination: noteExport("无法确认目标，请选择本机私有文件夹。");break;
            case renderRejected: noteExport("素材或选区无法导出，原轨未修改。");break;
            case failed: noteExport("未能另存，请确认试听已停止且目标可写。");break;
        }
        refresh();
    }
    std::unique_ptr<Workspace> editor_;
    std::shared_ptr<ExactVisit> visit_;
    Queue queue_;
    const ExactVisit::ExportWorker exportWorker_;
    controls::a::Controls audition_;
    graph::OutputChooser output_;
    juce::Label startTitle_,endTitle_,status_,exportStatus_;
    juce::TextEditor first_,last_;
    juce::TextButton choose_,saveWet_,cancelWet_;
    std::optional<ExactVisit::ExportTicket> exportPending_;
    std::unique_ptr<juce::FileChooser> exportPicker_;
    audition::Project displayed_{};
    Id serial_{};
    bool queued_{},hasShown_{},closed_{};
};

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
        auto page=std::make_unique<Workbench>(std::move(workspace),candidate,worker_->queue(),
                                              std::move(services.exportWet));
        const auto safe=SafePointer<Workbench>(page.get());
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
    SafePointer<Workbench> shown_;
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
