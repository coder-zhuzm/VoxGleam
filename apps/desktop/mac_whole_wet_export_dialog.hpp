#pragma once
#if defined(VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW
#include "apps/desktop/mac_long_wet_export_worker.hpp"
#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include <limits>

namespace desktop::mac_whole_wet_export {
namespace worker=long_wet_export;
namespace mac=voxgleam::recording::mac_capture;
using Bridge=mac::Bridge;
using Summary=Bridge::VocalPairSummary;
inline juce::String t(const char* s) {return juce::String::fromUTF8(s);}

// Workbench/UI-owner only. A gesture owns the exact saved take and one new
// path from the chooser. Behind the worker's publication guard the bridge
// independently retires the archive on leave, a replacement take or observed
// privacy loss. The worker itself never navigates, opens devices or reads UI.
class Dialog final : public juce::Component {
public:
    using Current=std::function<std::optional<Summary>()>;
    using Acquire=std::function<Bridge::Lease(const worker::Ticket&)>;
    Dialog(Bridge& bridge,std::uint64_t owner,Current current,Acquire acquire)
        :bridge_(bridge),owner_(owner),current_(std::move(current)),acquire_(std::move(acquire)) {}
    ~Dialog() override {dismiss();job_.reset();}
    std::function<void()> changed;
#if defined(VOXGLEAM_BUILD_WHOLE_WET_EXPORT_GUI_FIXTURE) && VOXGLEAM_BUILD_WHOLE_WET_EXPORT_GUI_FIXTURE
    inline static std::function<void(std::function<void(juce::File)>)> fixturePicker;
#endif
    [[nodiscard]] bool busy() const noexcept {return bool(job_);}
    [[nodiscard]] bool engaged() const noexcept {return choosing_ || busy();}
    [[nodiscard]] juce::String status() const {return note_;}
    void dismiss() noexcept {
        choosing_=false;picker_.reset();
        if(job_) job_->revoke();
    }
    void clear() noexcept {if(!engaged()) note_.clear();}
    void begin(const Summary& pressed) noexcept try {
        if(engaged() || !owner_ || current_()!=pressed) return;
        if(epoch_==std::numeric_limits<std::uint64_t>::max()) {say("无法开始另存。");return;}
        const auto nonce=++epoch_;
        choosing_=true;
        say("选择一个新的双声道 WAV 文件…");
        if(!choosing_ || epoch_!=nonce) return;
        auto receive=[safe=SafePointer<Dialog>(this),pressed,nonce](juce::File file) {
            juce::MessageManager::callAsync([safe,pressed,nonce,file=std::move(file)] {
                if(safe) safe->chosen(pressed,nonce,file);
            });
        };
#if defined(VOXGLEAM_BUILD_WHOLE_WET_EXPORT_GUI_FIXTURE) && VOXGLEAM_BUILD_WHOLE_WET_EXPORT_GUI_FIXTURE
        if(fixturePicker) {fixturePicker(std::move(receive));return;}
#endif
        picker_=std::make_unique<juce::FileChooser>(t("另存整轨湿声为新的 WAV 文件"),juce::File{},"*.wav",true);
        picker_->launchAsync(juce::FileBrowserComponent::saveMode|juce::FileBrowserComponent::canSelectFiles,
                             [receive=std::move(receive)](const juce::FileChooser& f){receive(f.getResult());});
    } catch(...) {dismiss();say("无法打开文件选择。");}
    void tick() noexcept try {
        if(!job_) return;
        if(current_()!=approved_) job_->revoke();
        const auto result=job_->result();
        if(!result) return;
        job_.reset();approved_={};
        using enum worker::native::LongWetStatus;
        switch(*result) {
            case saved: say("整轨湿声已另存。");break;
            case cancelled:case stale: say("录音或页面已变化，未另存整轨湿声。");break;
            case invalidDestination: say("所选位置不可用。请选择本机私有文件夹中的新 WAV。");break;
            case exists: say("文件已存在，没有覆盖。请选择新文件名。");break;
            case sourceChanged: say("原始双轨文件已变化，未另存整轨湿声。");break;
            case failed: say("另存整轨湿声失败，原音轨未修改。");break;
        }
    } catch(...) {dismiss();say("另存整轨湿声中止。");}
private:
    void chosen(const Summary& source,std::uint64_t nonce,const juce::File& file) noexcept try {
        if(!choosing_ || nonce!=epoch_) return;
        choosing_=false;picker_.reset();
        if(file==juce::File{}) {say("已取消另存整轨湿声。");return;}
        const auto fresh=current_();
        if(fresh!=source) {say("录音已变化，未另存整轨湿声。");return;}
        const auto path=worker::Path(reinterpret_cast<const char8_t*>(file.getFullPathName().toRawUTF8()));
        auto folder=worker::Folder::pin(path.parent_path(),nonce,true);
        if(!folder) {say("无法确认文件夹。请选择本机私有文件夹。");return;}
        const worker::Ticket pressed{owner_,source.intent,source.lease,source.savedVersion};
        auto held=acquire_(pressed);
        if(!held || !held->current() || current_()!=source) {
            say("录音会话或工作台已变化，未另存。");return;
        }
        auto archive=bridge_.claimLongWetArchive(source,true);
        if(!archive || archive->rate()!=source.rate || archive->frames()!=source.frames) {
            say("无法确认原始湿声，未另存。");return;
        }
        const worker::NativeWorker::Source claim{pressed,std::move(archive)};
        job_=worker::NativeWorker::begin(claim,claim,nonce,nonce,std::move(*folder),path,true,std::move(held));
        if(!job_) {say("无法开始另存整轨湿声。");return;}
        approved_=source;
        say("正在另存整轨湿声，不加入伴奏…");
    } catch(...) {say("无法开始另存整轨湿声。");}
    void say(const char* s) noexcept try {note_=t(s);if(changed)changed();}catch(...){}
    Bridge& bridge_;
    const std::uint64_t owner_;
    Current current_;
    Acquire acquire_;
    std::uint64_t epoch_{};
    bool choosing_{};
    std::unique_ptr<juce::FileChooser> picker_;
    std::unique_ptr<worker::NativeWorker> job_;
    Summary approved_;
    juce::String note_;
};
}
#endif
