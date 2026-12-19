#pragma once
#include "apps/desktop/reviewed_capture_folder.hpp"
#include "apps/desktop/take_arrangement_save.hpp"
#include "core/recording/mac_capture_bridge.hpp"
#include <juce_gui_basics/juce_gui_basics.h>
#include <atomic>
#include <charconv>
#include <functional>
#include <memory>
#include <string_view>
#include <thread>

namespace desktop::mac_vocal_pair_export {
namespace save=voxgleam::desktop::take_arrangement_save;
namespace edit=save::edit;
namespace fs=std::filesystem;
using Folder=mac_capture_app::ReviewedCaptureFolder;
using Bridge=voxgleam::recording::mac_capture::Bridge;
inline juce::String text(const char* s) {return juce::String::fromUTF8(s);}

// Decimal seconds, at microsecond precision. Round once to the actual input
// sample frame. Never infer an end from an empty input or silently clamp it.
[[nodiscard]] inline std::optional<edit::Frame> frame(std::string_view s,unsigned rate) noexcept {
    if(rate!=44100 && rate!=48000) return {};
    const auto point=s.find('.');
    const auto seconds=s.substr(0,point);
    const auto fraction=point==s.npos?std::string_view{}:s.substr(point+1);
    if(seconds.empty() || seconds.size()>3 || fraction.size()>6 || (point!=s.npos && fraction.empty())) return {};
    const auto parse=[](std::string_view d,unsigned& n) noexcept {
        if(d.empty() || d.find_first_not_of("0123456789")!=d.npos) return false;
        const auto r=std::from_chars(d.data(),d.data()+d.size(),n);
        return r.ec==std::errc{} && r.ptr==d.data()+d.size();
    };
    unsigned whole{},part{};
    if(!parse(seconds,whole) || (!fraction.empty() && !parse(fraction,part)) ||
       whole>voxgleam::app::maxSelectionSeconds) return {};
    for(auto i=fraction.size();i<6;++i) part*=10;
    const auto us=std::uint64_t(whole)*1000000+part;
    return (us*rate+500000)/1000000;
}
struct Source {
    save::Ticket ticket;
    std::shared_ptr<const save::Pair> pair;
};

// Production chooser and the actual Workbench-owned save intent. No cached
// waveform, source path, fallback folder, music device or live output here.
// While a job exists the same Capture Authority token blocks native capture
// and playback. The host also blocks editor/scope/page changes until tick()
// consumes the worker result. All approval data apart from the live folder
// observation is immutable for that transaction. The worker never calls UI.
class Dialog final : public juce::Component {
public:
    using Current=std::function<std::optional<Source>()>;
    using Acquire=std::function<Bridge::Lease(const save::Ticket&)>;
#if defined(VOXGLEAM_BUILD_PAIRED_EXPORT_GUI_FIXTURE) && VOXGLEAM_BUILD_PAIRED_EXPORT_GUI_FIXTURE
    // The fixture can drive the UI chooser and slow observation, but both
    // still pass the same real private-folder pin and worker save guards.
    inline static std::function<void(std::function<void(juce::File)>)> fixturePicker;
    inline static std::function<void()> fixtureObserve;
#endif
    Dialog(juce::Component& anchor,Current current,Acquire acquire)
        :anchor_(anchor),current_(std::move(current)),acquire_(std::move(acquire)) {}
    ~Dialog() override {dismiss();worker_.request_stop();}
    Dialog(const Dialog&)=delete;
    Dialog& operator=(const Dialog&)=delete;
    std::function<void()> changed;
    [[nodiscard]] bool busy() const noexcept {return bool(job_);}
    [[nodiscard]] bool engaged() const noexcept {return busy() || bool(range_) || bool(picker_) || choosing_;}
    [[nodiscard]] const juce::String& status() const noexcept {return status_;}
    [[nodiscard]] const juce::String& detail() const noexcept {return detail_;}

    void dismiss() noexcept {
        epoch_=0;choosing_=false;picker_.reset();
        if(auto* dialog=range_.getComponent()) {range_=nullptr;dialog->exitModalState(0);}
    }
    void clear() {if(!engaged()) {status_.clear();detail_.clear();}}
    void begin(const save::Ticket& pressed) noexcept try {
        if(engaged()) return;
        const auto active=activeSource(pressed);
        if(!active) {say("录音已变化，无法另存。","请载入要另存的双轨录音。");return;}
        const auto info=save::preview::sourceStamp(*active->pair,pressed);
        const auto nonce=next();
        if(!info || !nonce) {say("无法打开片段选择。");return;}
        epoch_=nonce;clear();
        auto box=std::make_unique<juce::AlertWindow>(text("另存湿声片段"),text("只影响另存，不改变回听或原音轨。"),
                                                     juce::MessageBoxIconType::NoIcon,&anchor_);
        range_=box.get();
        box->setComponentID("wet.export.range");
        box->addTextEditor("wet.in", "0.000000",text("起点（秒）"));
        box->addTextEditor("wet.out", juce::String(double(info->frames)/info->rate,6),text("终点（秒）"));
        box->addButton(text("选择另存位置…"),1,juce::KeyPress(juce::KeyPress::returnKey));
        box->addButton(text("取消"),0,juce::KeyPress(juce::KeyPress::escapeKey));
        const auto validate=[safe=SafePointer<Dialog>(this),nonce,info=*info] {
            if(!safe || nonce!=safe->epoch_ || !safe->range_) return;
            const auto range=safe->rangeFromDialog(info);
            safe->range_->getButton(text("选择另存位置…"))->setEnabled(bool(range));
            safe->range_->setMessage(text(range?"只影响另存，不改变回听或原音轨。":"范围无效。起点必须早于终点，且不得超过录音时长。"));
        };
        box->getTextEditor("wet.in")->onTextChange=validate;box->getTextEditor("wet.out")->onTextChange=validate;
        validate();
        box->enterModalState(true,juce::ModalCallbackFunction::create(
            [safe=SafePointer<Dialog>(this),pressed,nonce,info=*info](int answer) {
                if(!safe || safe->epoch_!=nonce) return;
                const auto extent=safe->rangeFromDialog(info);
                safe->range_=nullptr;
                if(answer!=1) {safe->epoch_=0;safe->say("已取消另存。");return;}
                if(!extent || !safe->activeSource(pressed)) {safe->epoch_=0;safe->say("录音或范围已变化，未写入。");return;}
                safe->choose(pressed,*extent,nonce);
            }),true);
        (void)box.release(); // JUCE owns the shown modal until dismissal
        notify();
    } catch(...) {dismiss();say("未能打开片段选择。");}
    void tick() {
        if(!job_) return;
        if(!job_->done.load(std::memory_order_acquire)) {
            const auto active=activeSource(job_->source.ticket);
            if(!active || active->pair!=job_->source.pair) {
                job_->scopeRevoked.store(true,std::memory_order_release);
                worker_.request_stop();
            }
            return;
        }
        if(worker_.joinable()) worker_.join();
        auto finished=std::exchange(job_,{});
        held_.reset();epoch_=0;
        switch(finished->result.status) {
            case save::SaveStatus::saved:
                if(finished->result.file && finished->result.file->approval==finished->approval) {
                    const auto path=finished->result.file->approval.destination.path.u8string();
                    const auto name=finished->result.file->approval.destination.path.filename().u8string();
                    status_=text("已另存：")+juce::String::fromUTF8(reinterpret_cast<const char*>(name.c_str()));
                    detail_=juce::String::fromUTF8(reinterpret_cast<const char*>(path.c_str()));
                    notify();return;
                }
                say("未能确认另存结果。");return;
            case save::SaveStatus::alreadyExists: say("该文件已存在，未覆盖。","请选一个新的 WAV 文件名。");return;
            case save::SaveStatus::stale: say("录音或目标文件夹已变化，未写入。");return;
            case save::SaveStatus::invalidDestination: say("无法确认另存位置，未写入。");return;
            case save::SaveStatus::renderRejected: say("无法生成所选湿声片段，未写入。");return;
            case save::SaveStatus::cancelled:
                say(finished->scopeRevoked.load(std::memory_order_acquire)?"录音权限或会话已变化，另存中止。":"已取消另存。");
                return;
            default: say("另存失败，未改动原音轨。");return;
        }
    }
private:
    struct Job {
        Source source;
        edit::Editor editor;
        Folder folder;
        save::Approval approval;
        save::Result result;
        std::atomic_bool done{},scopeRevoked{};
        Job(Source s,edit::Editor e,Folder f,save::Approval a)
            :source(std::move(s)),editor(std::move(e)),folder(std::move(f)),approval(std::move(a)) {}
        void run(std::stop_token stop) noexcept {
            const auto& selected=approval.destination;
            const auto& work=approval.arrangement;
            const auto observe=[&]() -> save::Observed {
#if defined(VOXGLEAM_BUILD_PAIRED_EXPORT_GUI_FIXTURE) && VOXGLEAM_BUILD_PAIRED_EXPORT_GUI_FIXTURE
                if(fixtureObserve) fixtureObserve();
#endif
                const auto stamp=save::preview::sourceStamp(*source.pair,source.ticket);
                if(stop.stop_requested() || scopeRevoked.load(std::memory_order_acquire) || !stamp ||
                   *stamp!=work.sealedWet || editor.revision()!=work.revision ||
                   source.ticket!=work.ticket || !folder.borrow(selected.path.parent_path(),selected.chooserRevision)) return {};
                return {{{work.editorInstance,editor.revision(),work.extent,source.ticket,*stamp,std::nullopt,{}},
                         {selected.chooserRevision,selected.folderIdentity,selected.path,true}},&editor,source.pair.get()};
            };
            result=save::saveNew({approval,true},{work.editorInstance,editor,*source.pair,std::nullopt,{}},observe,stop);
            done.store(true,std::memory_order_release);
        }
    };
    static std::uint64_t next() noexcept {
        static std::atomic<std::uint64_t> serial{};
        auto last=serial.load();
        while(last!=std::numeric_limits<std::uint64_t>::max()) if(serial.compare_exchange_weak(last,last+1)) return last+1;
        return 0;
    }
    [[nodiscard]] std::optional<Source> activeSource(const save::Ticket& exact) const noexcept try {
        auto actual=current_?current_():std::nullopt;
        if(!actual || actual->ticket!=exact || !actual->pair || !actual->pair->current(exact)) return {};
        return actual;
    } catch(...) {return {};}
    [[nodiscard]] std::optional<edit::Range> rangeFromDialog(const edit::SourceStamp& source) const {
        if(!range_) return {};
        const auto in=frame(range_->getTextEditorContents("wet.in").trim().toStdString(),source.rate);
        const auto out=frame(range_->getTextEditorContents("wet.out").trim().toStdString(),source.rate);
        if(!in || !out || *in>=*out || *out>source.frames) return {};
        return edit::Range{*in,*out};
    }
    void choose(const save::Ticket& ticket,edit::Range extent,std::uint64_t nonce) try {
        choosing_=true;say("正在选择另存位置…");
        auto receive=[safe=SafePointer<Dialog>(this),ticket,extent,nonce](juce::File chosen) {
            juce::MessageManager::callAsync([safe,ticket,extent,nonce,chosen=std::move(chosen)] {
                if(!safe || safe->epoch_!=nonce || !safe->choosing_) return;
                safe->choosing_=false;safe->picker_.reset();
                if(chosen==juce::File{}) {safe->epoch_=0;safe->say("已取消另存。");return;}
                safe->confirmed(ticket,extent,nonce,chosen);
            });
        };
#if defined(VOXGLEAM_BUILD_PAIRED_EXPORT_GUI_FIXTURE) && VOXGLEAM_BUILD_PAIRED_EXPORT_GUI_FIXTURE
        if(fixturePicker) {fixturePicker(std::move(receive));return;}
#endif
        picker_=std::make_unique<juce::FileChooser>(text("选择一个新的湿声 WAV 文件"),juce::File{},"*.wav",true);
        picker_->launchAsync(juce::FileBrowserComponent::saveMode|juce::FileBrowserComponent::canSelectFiles,
                             [receive=std::move(receive)](const juce::FileChooser& f) mutable {receive(f.getResult());});
    } catch(...) {choosing_=false;picker_.reset();epoch_=0;say("未能打开另存位置选择。");}
    void confirmed(const save::Ticket& ticket,edit::Range extent,std::uint64_t nonce,const juce::File& chosen) try {
        if(busy() || epoch_!=nonce) return;
        auto input=activeSource(ticket);
        if(!input) {say("录音已变化，未写入。");return;}
        const auto stamp=save::preview::sourceStamp(*input->pair,ticket);
        const auto path=fs::path(reinterpret_cast<const char8_t*>(chosen.getFullPathName().toRawUTF8()));
        if(!save::io::detail::nameAllowed(path)) {say("请选择带 .wav 扩展名的新文件。");return;}
        auto folder=Folder::pin(path.parent_path(),nonce,true);
        if(!folder || !folder->borrow(path.parent_path(),nonce)) {
            say("所选文件夹无法授权另存。","请选本机、仅自己可访问的私有文件夹。");return;
        }
        if(!stamp || !extent.valid() || extent.end>stamp->frames) {say("范围已失效，未写入。");return;}
        const std::array catalog{*stamp};
        const std::array clips{edit::Clip{1,*stamp,{0,stamp->frames},0}};
        auto editor=edit::Editor::create(stamp->rate,clips,catalog);
        if(!editor) {say("未能生成片段，未写入。");return;}
        const auto trim=editor->trim(editor->revision(),1,extent,catalog);
        if(trim!=edit::Status::ok && trim!=edit::Status::unchanged) {say("范围已失效，未写入。");return;}
        auto token=acquire_?acquire_(ticket):Bridge::Lease{};
        if(!token || !token->current()) {say("当前不能另存。","请先停止回听或录音，再重新选择。");return;}
        const auto editorId=next(), pinnedIdentity=next();
        if(!editorId || !pinnedIdentity) {say("另存权限不可用，未写入。");return;}
        // The exact extent begins at the user's input marker, so the WAV
        // contains just this interval; there is no surrounding silence.
        const save::Approval selected{{editorId,editor->revision(),extent,ticket,*stamp,std::nullopt,{}},
                                      {nonce,pinnedIdentity,path,true}};
        if(worker_.joinable()) worker_.join();
        job_=std::make_shared<Job>(std::move(*input),std::move(*editor),std::move(*folder),selected);
        held_=std::move(token); // editor/capture/transport frozen until worker receipt
        worker_=std::jthread([job=job_](std::stop_token stop){job->run(stop);});
        say("正在另存湿声…","完成后可以继续录音、回听或切页。");
    } catch(...) {job_.reset();held_.reset();say("未能开始另存。");}
    void notify() noexcept try {if(changed) changed();} catch(...) {}
    void say(const char* value,const char* explanation="") noexcept try {status_=text(value);detail_=text(explanation);notify();} catch(...) {}
    juce::Component& anchor_;
    Current current_;
    Acquire acquire_;
    std::uint64_t epoch_{};
    bool choosing_{};
    SafePointer<juce::AlertWindow> range_;
    std::unique_ptr<juce::FileChooser> picker_;
    std::shared_ptr<Job> job_;
    Bridge::Lease held_;
    std::jthread worker_; // destruction joins before releasing the authority
    juce::String status_,detail_;
};
}
