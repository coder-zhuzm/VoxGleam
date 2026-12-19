#pragma once

#include "apps/desktop/selected_backing_interval.hpp"
#include "apps/desktop/take_arrangement_save.hpp"
#include "core/use_case/native_backing_choice.hpp"
#include <juce_gui_basics/juce_gui_basics.h>
#include <atomic>
#include <functional>
#include <limits>
#include <memory>
#include <thread>

namespace desktop::mac_wet_backing_review {
namespace interval=voxgleam::desktop::selected_backing_interval;
namespace save=voxgleam::desktop::take_arrangement_save;
namespace native=voxgleam::app::native_backing_choice;
namespace wav=native::wav;
inline juce::String t(const char* label) {return juce::String::fromUTF8(label);}

struct Frozen {
    interval::Plan shown;
    native::PhysicalFile object;
    std::shared_ptr<const wav::SelectedFile> pinned;
    std::shared_ptr<const wav::Snapshot> samples;
    save::Attenuation gain;

    // Synchronous metadata only. Must call unchanged() separately on the
    // same owned descriptor in the non-RT save worker before committing.
    [[nodiscard]] std::optional<save::BackingRead> borrow() const noexcept {
        if(!pinned || !samples) return {};
        const auto id=samples->identity();
        const auto& source=shown.backing;
        const auto& part=shown.backingRead;
        if(id.volume!=object.volume || id.inode!=object.inode ||
           id.selection.owner!=source.pickedBy.take.owner ||
           id.selection.chooserRevision!=source.pickedBy.chooserRevision ||
           id.selection.projectRate!=source.rate || id.selection.role!=wav::Role::backing ||
           samples->rate()!=source.rate || samples->frames()!=source.frames ||
           samples->channels()!=source.channels || !part.valid() || part.end>source.frames ||
           !shown.overlap.valid() || shown.overlap.end-shown.overlap.begin!=part.end-part.begin)
            return {};
        auto view=samples->at(shown.overlap.begin);
        const auto start=static_cast<std::size_t>(part.begin), n=static_cast<std::size_t>(part.end-part.begin);
        view.audio.left=view.audio.left.subspan(start,n);
        if(!view.audio.right.empty()) view.audio.right=view.audio.right.subspan(start,n);
        return save::BackingRead{{save::AudioRole::backing,id.selection.owner,id.selection.chooserRevision,
                                  source.rate,source.channels,shown.overlap.begin,n},view};
    }
};

class Review final : public juce::Component {
public:
    using Distinct=std::function<bool(const save::Ticket&,native::PhysicalFile)>;
    using Parse=std::function<std::optional<interval::Frame>(std::string_view,unsigned)>;
    using Current=std::function<bool(const save::Ticket&)>;
#if defined(VOXGLEAM_BUILD_WET_BACKING_EXPORT_GUI_FIXTURE) && VOXGLEAM_BUILD_WET_BACKING_EXPORT_GUI_FIXTURE
    inline static std::function<void(std::function<void(juce::File)>)> fixturePicker;
#endif
    Review(save::Ticket take,std::shared_ptr<const save::Pair> pair,Distinct distinct,Parse parse,Current current)
        :take_(take),pair_(std::move(pair)),distinct_(std::move(distinct)),parse_(std::move(parse)),current_(std::move(current)) {
        setSize(440,107);
        for(auto* c:std::array<juce::Component*,8>{&description_,&pick_,&remove_,&offset_,&offsetLabel_,&wetLabel_,&bedLabel_,&wetGain_})
            addAndMakeVisible(*c);
        addAndMakeVisible(bedGain_);
        description_.setComponentID("backing.status");
        pick_.setComponentID("backing.choose");pick_.setButtonText(t("选择伴奏 WAV…"));
        remove_.setComponentID("backing.remove");remove_.setButtonText(t("移除"));
        offset_.setComponentID("backing.offset");offset_.setTitle(t("伴奏起点（秒）"));offset_.setText("0.000000",false);
        offsetLabel_.setText(t("伴奏起点（秒）"),juce::dontSendNotification);
        wetLabel_.setText(t("湿声 %"),juce::dontSendNotification);
        bedLabel_.setText(t("伴奏 %"),juce::dontSendNotification);
        for(auto* s:{&wetGain_,&bedGain_}) {
            s->setRange(0,100,1);s->setValue(100,juce::dontSendNotification);
            s->setSliderStyle(juce::Slider::LinearHorizontal);s->setTextBoxStyle(juce::Slider::TextBoxRight,false,41,21);
            s->onValueChange=[this]{notify();};
        }
        wetGain_.setComponentID("backing.wet-gain");bedGain_.setComponentID("backing.gain");
        wetGain_.setTitle(t("湿声保留比例"));bedGain_.setTitle(t("伴奏保留比例"));
        pick_.onClick=[this]{pick();};remove_.onClick=[this]{reset();};
        offset_.onTextChange=[this]{notify();};
        show(t("不使用伴奏"),State::none);
    }
    ~Review() override { retire(); }
    std::function<void()> changed;
    void resized() override {
        auto r=getLocalBounds().reduced(3);
        description_.setBounds(r.removeFromTop(23));
        auto first=r.removeFromTop(30);
        pick_.setBounds(first.removeFromLeft(132).reduced(1));
        remove_.setBounds(first.removeFromLeft(53).reduced(1));
        offsetLabel_.setBounds(first.removeFromLeft(112).reduced(1));offset_.setBounds(first.reduced(2));
        auto second=r.removeFromTop(32);
        wetLabel_.setBounds(second.removeFromLeft(62));wetGain_.setBounds(second.removeFromLeft(127));
        bedLabel_.setBounds(second.removeFromLeft(62));bedGain_.setBounds(second.reduced(2));
    }
    void retire() noexcept {
        if(gate_) gate_->live.store(false,std::memory_order_release);
        gate_.reset();picker_.reset();worker_.request_stop();ready_={};revision_=0;
    }
    [[nodiscard]] bool none() const noexcept {return state_==State::none;}
    [[nodiscard]] juce::String problem(interval::Range wet) const {
        if(none()) return {};
        if(state_!=State::ready || !ready_) return t("请选择可用的伴奏，或明确移除后另存。");
        const auto off=offsetFrame();
        if(!off) return t("伴奏起点无效。请输入非负秒数，最多六位小数。");
        const auto align=resolved(wet,*off);
        if(align.status==interval::Status::noOverlap) return t("伴奏与这段湿声不重叠，请调整伴奏起点或选区。");
        if(align.status!=interval::Status::ready) return t("伴奏位置或录音已变化，请重新确认。");
        return {};
    }
    [[nodiscard]] std::optional<Frozen> freeze(interval::Range wet) const {
        const auto off=offsetFrame();
        if(!ready_ || !off || !current_ || !current_(take_) || !distinct_ || !distinct_(take_,ready_->object)) return {};
        const auto result=resolved(wet,*off);
        if(!result.plan) return {};
        Frozen frozen{*result.plan,ready_->object,ready_->file,ready_->audio,{wetGain_.getValue()/100.,bedGain_.getValue()/100.}};
        if(!frozen.borrow()) return {};
        return frozen;
    }
private:
    enum class State {none,choosing,opening,loading,ready,failed};
    struct Gate {
        explicit Gate(native::PickerApproval permitted):approval(std::move(permitted)) {}
        native::PickerApproval approval;
        std::atomic_bool live{true};
        [[nodiscard]] std::optional<native::PickerApproval> observed() const {
            if(!live.load(std::memory_order_acquire)) return {};
            return approval;
        }
    };
    struct Ready {
        interval::Backing geometry;
        native::PhysicalFile object;
        std::shared_ptr<const wav::SelectedFile> file;
        std::shared_ptr<const wav::Snapshot> audio;
    };
    [[nodiscard]] static std::uint64_t next() noexcept {
        static std::atomic_uint64_t last{};
        auto n=last.load();
        while(n!=std::numeric_limits<std::uint64_t>::max()) if(last.compare_exchange_weak(n,n+1)) return n+1;
        return 0;
    }
    [[nodiscard]] static juce::String leafName(const std::filesystem::path& path) {
        const auto raw=path.filename().u8string();
        const auto name=juce::String::fromUTF8(reinterpret_cast<const char*>(raw.c_str()));
        juce::String safe;
        for(const auto c:name) {
            if(c<32 || (c>=127 && c<=159) || (c>=0x202a && c<=0x202e) || (c>=0x2066 && c<=0x2069))
                safe+=juce::juce_wchar(' ');
            else safe+=c;
        }
        return safe.substring(0,120);
    }
    void pick() noexcept try {
        if(worker_.joinable() || picker_ || state_==State::choosing || !pair_ ||
           !current_ || !current_(take_) || !pair_->current(take_)) return;
        retire();const auto rev=next();
        if(!rev) {show(t("无法开始选择伴奏"),State::failed);return;}
        revision_=rev;name_.clear();
        show(t("请选择一个本地伴奏 WAV"),State::choosing);
        auto complete=[safe=SafePointer<Review>(this),rev](juce::File f) {
            juce::MessageManager::callAsync([safe,rev,f=std::move(f)]{if(safe) safe->picked(rev,f);});
        };
#if defined(VOXGLEAM_BUILD_WET_BACKING_EXPORT_GUI_FIXTURE) && VOXGLEAM_BUILD_WET_BACKING_EXPORT_GUI_FIXTURE
        if(fixturePicker) {fixturePicker(std::move(complete));return;}
#endif
        picker_=std::make_unique<juce::FileChooser>(t("选择本地伴奏 WAV"),juce::File{},"*.wav",true);
        picker_->launchAsync(juce::FileBrowserComponent::openMode|juce::FileBrowserComponent::canSelectFiles,
            [complete=std::move(complete)](const juce::FileChooser& f) mutable {complete(f.getResult());});
    } catch(...) {retire();show(t("无法打开伴奏选择器"),State::failed);}
    [[nodiscard]] bool current(const std::shared_ptr<Gate>& gate) const {
        return gate && gate==gate_ && revision_==gate->approval.selection.chooserRevision &&
            gate->live.load(std::memory_order_acquire) && current_ && current_(take_);
    }
    void picked(std::uint64_t rev,const juce::File& file) noexcept try {
        if(rev!=revision_ || state_!=State::choosing) return;
        picker_.reset();
        const auto timeline=pair_->timeline(take_);
        if(!timeline || !current_ || !current_(take_)) {show(t("录音已变化"),State::failed);return;}
        if(file==juce::File{}) {show(t("未选择伴奏"),State::failed);return;}
        const auto path=std::filesystem::path(reinterpret_cast<const char8_t*>(file.getFullPathName().toRawUTF8()));
        native::PickerApproval request{{take_.owner,rev,wav::Role::backing,timeline->rate},path};
        auto choice=native::Choice::accept(request,true);
        if(!choice) {show(t("请选择实际存在的本地 WAV"),State::failed);return;}
        name_=leafName(path);
        auto gate=std::make_shared<Gate>(std::move(request));gate_=gate;
        worker_=std::jthread([safe=SafePointer<Review>(this),gate,choice=std::move(*choice)](std::stop_token stop) mutable {
            auto result=std::move(choice).open([&]{return gate->observed();},stop);
            try {
                auto value=std::make_shared<native::Result>(std::move(result));
                juce::MessageManager::callAsync([safe,gate,value]{if(safe) safe->opened(gate,*value);});
            } catch(...) {juce::MessageManager::callAsync([safe,gate]{if(safe) safe->failedWorker(gate);});}
        });
        show(t("正在核验伴奏文件…"),State::opening);
    } catch(...) {retire();show(t("未能打开所选伴奏"),State::failed);}
    void opened(const std::shared_ptr<Gate>& gate,native::Result& result) noexcept try {
        if(worker_.joinable()) worker_.join();
        if(!current(gate)) {notify();return;}
        if(result.status!=native::Status::opened || !result.file || !result.identity) {
            show(t("无法确认本地文件。链接、换名或已变更的文件不导入。"),State::failed);return;
        }
        // No PCM access until the active bridge rules out both paired source
        // objects using the native chooser's actually held object identity.
        if(!distinct_ || !distinct_(take_,*result.identity)) {
            show(t("不能将当前干声、湿声或来源无法确认的文件用作伴奏。"),State::failed);return;
        }
        auto file=std::make_shared<const wav::SelectedFile>(std::move(*result.file));
        worker_=std::jthread([safe=SafePointer<Review>(this),gate,file,id=*result.identity](std::stop_token stop) {
            auto result=file->load(gate->approval.selection,[&]() -> wav::Selection {
                return gate->live.load(std::memory_order_acquire)?gate->approval.selection:wav::Selection{};
            },stop);
            try {
                auto value=std::make_shared<wav::Result>(std::move(result));
                juce::MessageManager::callAsync([safe,gate,file,id,value]{if(safe) safe->loaded(gate,file,id,*value);});
            } catch(...) {juce::MessageManager::callAsync([safe,gate]{if(safe) safe->failedWorker(gate);});}
        });
        show(t("正在读取伴奏信息…"),State::loading);
    } catch(...) {retire();show(t("未能读取伴奏"),State::failed);}
    void loaded(const std::shared_ptr<Gate>& gate,std::shared_ptr<const wav::SelectedFile> file,
                native::PhysicalFile object,wav::Result& result) noexcept try {
        if(worker_.joinable()) worker_.join();
        if(!current(gate)) {notify();return;}
        if(result.status!=wav::Status::loaded || !result.snapshot || !distinct_ || !distinct_(take_,object)) {
            switch(result.status) {
                case wav::Status::rateMismatch: show(t("伴奏采样率与录音不同。此处不做重采样。"),State::failed);break;
                case wav::Status::tooLarge: show(t("伴奏超出试装限制：180 秒或 72 MiB。"),State::failed);break;
                case wav::Status::invalidWav: show(t("不支持此 WAV。请选择单/双声道 PCM16、PCM24 或浮点32。"),State::failed);break;
                default: show(t("伴奏或录音已变化，未导入。"),State::failed);break;
            }
            return;
        }
        auto snapshot=std::make_shared<const wav::Snapshot>(std::move(*result.snapshot));
        const auto identity=snapshot->identity();
        if(identity.selection!=gate->approval.selection || identity.volume!=object.volume || identity.inode!=object.inode) {
            show(t("伴奏文件身份不一致，未导入。"),State::failed);return;
        }
        ready_=Ready{{{take_,revision_},snapshot->rate(),snapshot->channels(),snapshot->frames()},
                     object,std::move(file),snapshot};
        // Once pinned, no path-based retry or lookup remains on the owner.
        gate_->live.store(false,std::memory_order_release);gate_.reset();
        show(name_+"  ·  "+juce::String(snapshot->rate())+" Hz  ·  "+juce::String(snapshot->channels())+t(" 声道"),State::ready);
    } catch(...) {retire();show(t("未能核验伴奏快照"),State::failed);}
    void failedWorker(const std::shared_ptr<Gate>& gate) noexcept {
        if(worker_.joinable()) worker_.join();
        if(gate==gate_) show(t("未能准备伴奏"),State::failed);
        else notify();
    }
    void reset() {
        retire();name_.clear();offset_.setText("0.000000",false);
        wetGain_.setValue(100,juce::dontSendNotification);bedGain_.setValue(100,juce::dontSendNotification);
        show(t("不使用伴奏"),State::none);
    }
    [[nodiscard]] std::optional<interval::Frame> offsetFrame() const {
        const auto timeline=pair_->timeline(take_);
        return timeline && parse_?parse_(offset_.getText().trim().toStdString(),timeline->rate):std::nullopt;
    }
    [[nodiscard]] interval::Result resolved(interval::Range wet,interval::Frame offset) const noexcept {
        if(!ready_) return {};
        return interval::resolve(*pair_,{{take_,revision_},wet,offset},ready_->geometry);
    }
    void notify() noexcept try {
        const bool available=state_==State::ready;
        pick_.setEnabled(!worker_.joinable() && state_!=State::choosing);
        remove_.setEnabled(state_!=State::none);
        offset_.setEnabled(available);wetGain_.setEnabled(available);bedGain_.setEnabled(available);
        if(changed) changed();
    } catch(...) {}
    void show(const juce::String& label,State state) noexcept try {
        state_=state;description_.setText(label,juce::dontSendNotification);description_.setTooltip(label);notify();
    } catch(...) {}
    save::Ticket take_;
    std::shared_ptr<const save::Pair> pair_;
    Distinct distinct_;
    Parse parse_;
    Current current_;
    std::uint64_t revision_{};
    State state_{State::none};
    juce::String name_;
    std::optional<Ready> ready_;
    std::unique_ptr<juce::FileChooser> picker_;
    std::shared_ptr<Gate> gate_;
    juce::Label description_,offsetLabel_,wetLabel_,bedLabel_;
    juce::TextButton pick_,remove_;
    juce::TextEditor offset_;
    juce::Slider wetGain_,bedGain_;
    std::jthread worker_;
};
} // namespace desktop::mac_wet_backing_review
