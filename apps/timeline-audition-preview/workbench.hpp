// SPDX-License-Identifier: MIT
#pragma once
#include "apps/desktop/timeline_clip_edit_intents.hpp"
#include "apps/desktop/timeline_mac_output_chooser.hpp"
#include "apps/desktop/timeline_workbench_audition_ports.hpp"
#include "apps/timeline-audition-preview/visit.hpp"

namespace voxgleam::desktop::timeline_audition_preview {
namespace controls=timeline_workbench_audition;
inline juce::String tr(const char* s){return juce::String::fromUTF8(s);}

[[nodiscard]] inline std::optional<audition::Frame> frame(const juce::String& field) {
    return timeline_clip_edit::frame(field.toStdString());
}

template<class Workspace,class ExactVisit>
class Workbench final : public juce::Component {
    using Queue=timeline_project_executor::Serial::Queue;
    using ExportTicket=typename ExactVisit::ExportTicket;
    using ExportWorker=typename ExactVisit::ExportWorker;
public:
#if defined(VOXGLEAM_BUILD_TIMELINE_WET_MOUNT_FIXTURE)
    using TestPicker=std::function<void(std::function<void(juce::File)>)>;
#endif
    Workbench(std::unique_ptr<Workspace> editor,std::shared_ptr<ExactVisit> visit,Queue queue,ExportWorker exportWorker
#if defined(VOXGLEAM_BUILD_TIMELINE_WET_MOUNT_FIXTURE)
              ,TestPicker testPicker
#endif
              )
        :editor_(std::move(editor)),visit_(std::move(visit)),queue_(std::move(queue)),
         exportWorker_(std::move(exportWorker)),
#if defined(VOXGLEAM_BUILD_TIMELINE_WET_MOUNT_FIXTURE)
         testPicker_(std::move(testPicker)),
#endif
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
        pickerOpen_=false;exportPicker_.reset();exportPending_.reset();
        audition_.retire();
        output_.retire();
        editor_->retire();
        setEnabled(false);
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
        if(isShowing())hasShown_=true;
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
        choose_.setEnabled(rangeReady);saveWet_.setEnabled(rangeReady && bool(exportWorker_) && !isPlaying());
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
    static constexpr auto folderHelp="选择本机 APFS 文件夹（权限 700、无共享），使用新 WAV 名称。";
    [[nodiscard]] bool isPlaying() const {
        const auto transport=visit_->owner()->projection().transport;
        return transport && transport->state==controls::a::TransportState::playing;
    }
    void beginExport() noexcept try {
        if(closed_ || !isShowing() || exportPending_ || queued_ || !exportWorker_)return;
        if(isPlaying()) {
            noteExport("请暂停试听后再另存。");return;
        }
        const auto begin=frame(first_.getText()),end=frame(last_.getText());
        if(!begin || !end || *begin>=*end){noteExport("请输入有效的湿声起止帧。");return;}
        const auto ticket=visit_->beginExport(displayed_,{*begin,*end});
        if(!ticket){noteExport("工程已变、正忙或区间超出 WAV 上限。");return;}
        exportPending_=ticket;
        pickerOpen_=true;
        auto receive=[safe=SafePointer<Workbench>(this),ticket=*ticket](const juce::File& selected) {
            if(!safe || !safe->pickerOpen_ || safe->exportPending_!=ticket)return;
            std::shared_ptr<const wet_export::Picked> approved;
            if(safe->isShowing() && !safe->closed_ && !safe->visit_->retired() && selected!=juce::File{}) try {
                approved=wet_export::Picked::pin(ticket.window.selection,
                    wet_export::fs::path(selected.getFullPathName().toRawUTF8()),true,ticket.stop);
            } catch(...) {}
            juce::MessageManager::callAsync([safe,ticket,approved,chosen=selected!=juce::File{}] {
                if(safe)safe->destinationPicked(ticket,approved,chosen);
            });
        };
#if defined(VOXGLEAM_BUILD_TIMELINE_WET_MOUNT_FIXTURE)
        if(testPicker_)testPicker_(std::move(receive));
        else
#endif
        {
            exportPicker_=std::make_unique<juce::FileChooser>(tr("另存剪辑湿声为新的立体声 WAV"),juce::File{},"*.wav",true);
            exportPicker_->launchAsync(juce::FileBrowserComponent::saveMode|juce::FileBrowserComponent::canSelectFiles,
                [safe=SafePointer<Workbench>(this),receive=std::move(receive)](const juce::FileChooser& picker) {
                    if(safe && safe->exportPicker_.get()==&picker)receive(picker.getResult());
                });
        }
        noteExport(folderHelp);refresh();
    } catch(...) {
        if(exportPending_)finishExport(*exportPending_,wet_export::S::failed,false);
        noteExport("无法打开湿声另存选择器。");
    }
    void cancelExport() {
        if(!exportPending_)return;
        const auto exact=*exportPending_;
        visit_->cancelExport(exact);
        if(pickerOpen_)finishExport(exact,wet_export::S::cancelled,false);
        else {noteExport("正在取消另存…");refresh();}
    }
    void destinationPicked(const ExportTicket& ticket,
                           std::shared_ptr<const wet_export::Picked> picked,bool chosen) noexcept try {
        if(closed_ || visit_->retired() || !isShowing() || !pickerOpen_ || exportPending_!=ticket)return;
        pickerOpen_=false;exportPicker_.reset();
        if(!picked || ticket.stop.stop_requested()) {
            finishExport(ticket,ticket.stop.stop_requested() || !chosen?
                wet_export::S::cancelled:wet_export::S::invalidDestination,false);return;
        }
        if(!queue_([safe=SafePointer<Workbench>(this),visit=visit_,worker=exportWorker_,ticket,picked] {
            const auto result=visit->saveWet(ticket,worker,picked);
            const auto status=result.result.status;
            const auto& file=result.result.file;
            const bool exact=file && file->path==picked->metadata().path && file->sampleRate==ticket.project.rate &&
                file->startFrame==ticket.window.extent.begin && file->frames==ticket.window.extent.end-ticket.window.extent.begin;
            // The receipt describes the authorized target, not a fresh path
            // observation. Recheck that its component path still names the
            // held destination. Publication cannot be undone or retried here.
            const bool stillNamed=exact && bool(picked->current());
            juce::MessageManager::callAsync([safe,ticket,status,stillNamed] {
                if(safe)safe->finishExport(ticket,status,stillNamed);
            });
        })) {finishExport(ticket,wet_export::S::failed,false);return;}
        noteExport("正在另存选区湿声，不加入干声或伴奏…");
    } catch(...) {finishExport(ticket,wet_export::S::failed,false);}
    void finishExport(ExportTicket ticket,wet_export::S status,bool exact) {
        if(closed_ || visit_->retired() || !isShowing() || exportPending_!=ticket)return;
        visit_->cancelExport(ticket);pickerOpen_=false;exportPicker_.reset();exportPending_.reset();
        using enum wet_export::S;
        switch(status) {
            case saved: noteExport(exact?"选区湿声已另存。":"已写入所选目录，当前路径未确认，请核对。");break;
            case cancelled:case stale: noteExport("已取消或工程已变化，未另存。");break;
            case alreadyExists: noteExport("文件已存在，没有覆盖。");break;
            case invalidDestination: noteExport(folderHelp);break;
            case renderRejected: noteExport("素材或选区无法导出，原轨未修改。");break;
            case failed: noteExport("未能另存，请确认试听已停止且目标可写。");break;
        }
        refresh();
    }
    std::unique_ptr<Workspace> editor_;
    std::shared_ptr<ExactVisit> visit_;
    Queue queue_;
    const ExportWorker exportWorker_;
#if defined(VOXGLEAM_BUILD_TIMELINE_WET_MOUNT_FIXTURE)
    const TestPicker testPicker_;
#endif
    controls::a::Controls audition_;
    graph::OutputChooser output_;
    juce::Label startTitle_,endTitle_,status_,exportStatus_;
    juce::TextEditor first_,last_;
    juce::TextButton choose_,saveWet_,cancelWet_;
    std::optional<ExportTicket> exportPending_;
    std::unique_ptr<juce::FileChooser> exportPicker_;
    audition::Project displayed_{};
    Id serial_{};
    bool queued_{},hasShown_{},closed_{},pickerOpen_{};
};

}
