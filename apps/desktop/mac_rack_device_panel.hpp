#pragma once
#ifdef __APPLE__
#include "core/rack/coreaudio_native.hpp"
#include "core/rack/mac_device_owner.hpp"
#include "apps/desktop/mac_backing_strip.hpp"
#include "apps/desktop/mac_rack_refresh_selection.hpp"
#include "apps/desktop/device_timing_labels.hpp"
#include <CoreAudio/CoreAudio.h>
#include <CoreFoundation/CoreFoundation.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <limits>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>
#include <thread>
#include <unistd.h>

#ifndef VOXGLEAM_ENABLE_MAC_LIVE_RACK
#define VOXGLEAM_ENABLE_MAC_LIVE_RACK 0
#endif
#ifndef VOXGLEAM_MAC_COREAUDIO_SDK_GATE
#define VOXGLEAM_MAC_COREAUDIO_SDK_GATE 0
#endif
#if VOXGLEAM_ENABLE_MAC_LIVE_RACK && !VOXGLEAM_MAC_COREAUDIO_SDK_GATE
#error "Mac workbench live routing requires the consolidated Core Audio SDK gate"
#endif
#if VOXGLEAM_ENABLE_MAC_LIVE_RACK && !defined(__aarch64__) && !defined(__arm64__)
#error "The candidate live backend is Apple Silicon only"
#endif

namespace desktop {
namespace mac_rack_device {
using Id=voxgleam::rack::Id;
using namespace voxgleam::rack::core_audio;
enum class Access { unknown, notAuthorized, authorized };
using ReadAccess=Access(*)() noexcept;
enum class Gate { unknown, unconfirmedName, denied, busy, usable };

inline juce::String t(const char* utf8) { return juce::String::fromUTF8(utf8); }
template<class T>
bool read(const DuplexCandidate& c,AudioObjectPropertySelector selector,T& out) noexcept {
    const AudioObjectPropertyAddress p{selector,kAudioObjectPropertyScopeGlobal,kAudioObjectPropertyElementMain};
    UInt32 bytes=sizeof(T);
    return c.objectId && AudioObjectGetPropertyData(c.objectId,&p,0,nullptr,&bytes,&out)==noErr &&
        bytes==sizeof(T);
}
inline bool exactUid(const DuplexCandidate& c) noexcept {
    if (c.uid.empty() || c.uid.size()>1023 || c.uid.find('\0')!=c.uid.npos) return false;
    const CFStringRef expected=CFStringCreateWithBytes(kCFAllocatorDefault,
        reinterpret_cast<const UInt8*>(c.uid.data()),static_cast<CFIndex>(c.uid.size()),kCFStringEncodingUTF8,false);
    CFStringRef actual{};
    const bool fetched=read(c,kAudioDevicePropertyDeviceUID,actual);
    const bool exact=fetched && actual && expected && CFEqual(actual,expected);
    if (actual) CFRelease(actual);
    if (expected) CFRelease(expected);
    return exact;
}
inline juce::String verifiedName(const DuplexCandidate& c) {
    if (!exactUid(c)) return {};
    CFStringRef value{};
    const bool fetched=read(c,kAudioObjectPropertyName,value);
    std::array<char,512> bytes{};
    const bool known=fetched && value && CFStringGetCString(value,bytes.data(),
        static_cast<CFIndex>(bytes.size()),kCFStringEncodingUTF8);
    if (value) CFRelease(value);
    if (!known || !exactUid(c)) return {};
    const auto raw=t(bytes.data());
    if (raw.containsIgnoreCase(t(c.uid.c_str()))) return {};
    juce::String name;
    auto next=raw.getCharPointer();
    while (!next.isEmpty() && name.length()<64) {
        const auto cp=next.getAndAdvance();
        if (cp<32 || (cp>=127 && cp<=159) || (cp>=0x200b && cp<=0x200f) ||
            (cp>=0x2028 && cp<=0x202e) || (cp>=0x2066 && cp<=0x2069)) continue;
        name+=juce::String::charToString(cp);
    }
    return name.trim();
}
inline Gate accessGate(const Catalog& c,const std::vector<juce::String>& names,
                       std::size_t ordinal,ReadAccess readPermission) {
    if (!ordinal || ordinal>names.size() || ordinal>c.duplex.size()) return Gate::unknown;
    const auto& d=c.duplex[ordinal-1];
    pid_t hog{};
    if (!exactUid(d) || !read(d,kAudioDevicePropertyHogMode,hog) || !exactUid(d)) return Gate::unknown;
    if (hog!=-1 && hog!=getpid()) return Gate::busy;
    const auto a=readPermission?readPermission():Access::unknown;
    if (a==Access::notAuthorized) return Gate::denied;
    if (a!=Access::authorized) return Gate::unknown;
    const auto& name=names[ordinal-1];
    // Do not authorize real I/O from an ordinal or ambiguous vendor label.
    if (name.isEmpty() || c.duplex.size()>names.size() ||
        std::count_if(names.begin(),names.end(),[&](const auto& x){return x.equalsIgnoreCase(name);})!=1)
        return Gate::unconfirmedName;
    return Gate::usable;
}
}

// Construct/destroy on message thread. All inventory and acquisition work
// runs on one non-RT owner. Host calls leave() and waits for mayLeave()
// before hiding/destroying or navigating away from a live workbench.
class MacRackDevicePanel final : public juce::Component, private juce::Timer {
    using Monitor=voxgleam::rack::core_audio::MacDuplexMonitor;
    using Owner=voxgleam::rack::core_audio::MacDeviceOwner<Monitor>;
    using View=voxgleam::rack::core_audio::DeviceView;
    using Phase=voxgleam::rack::core_audio::OwnerPhase;
    using Notice=voxgleam::rack::core_audio::OwnerNotice;
    using Catalog=voxgleam::rack::core_audio::Catalog;
    using Gate=mac_rack_device::Gate;
    using Id=mac_rack_device::Id;
    static juce::String t(const char* s){return mac_rack_device::t(s);}
public:
    using ReadAccess=mac_rack_device::ReadAccess;
    // Host may inject only an approved, non-prompting microphone status
    // provider. Null or unknown never authorizes real capture.
    explicit MacRackDevicePanel(ReadAccess authorization=nullptr) {
        for (juce::Component* c : std::array<juce::Component*,11>{
            &refresh_,&devices_,&inputs_,&directOff_,&connect_,&monitorSwitch_,&stop_,&state_,&format_,&timing_,&backing_})
            addAndMakeVisible(c);
        refresh_.setButtonText(t("刷新设备"));
        refresh_.setTitle(t("更新设备与名义格式，不打开音频流"));
        devices_.setTextWhenNothingSelected(t("选择声卡"));
        devices_.setTitle(t("选择同一物理设备作为输入和耳返"));
        inputs_.setTextWhenNothingSelected(t("选择物理输入"));
        inputs_.setTitle(t("选择声卡的物理单声道输入"));
        for (int i=1;i<=32;++i) inputs_.addItem(t("输入 ")+juce::String(i),i);
        directOff_.setButtonText(t("已关闭声卡直通，已戴耳机"));
        directOff_.setTitle(t("避免硬件直通和软件耳返叠加"));
        stop_.setButtonText(t("停止并断开"));
        state_.setMinimumHorizontalScale(.8f);
        format_.setMinimumHorizontalScale(.8f);
        timing_.setMinimumHorizontalScale(.8f);
        timing_.setFont(juce::Font(juce::FontOptions(12.5f)));
        refresh_.onClick=[this] {
            clearConfirmations();
            directOff_.setToggleState(false,juce::dontSendNotification);
            send(Action::refresh);
        };
        const auto choose=[this] {
            clearConfirmations();
            directOff_.setToggleState(false,juce::dontSendNotification);
            if (devices_.getSelectedId() && inputs_.getSelectedId()) send(Action::select);
            else drawState();
        };
        devices_.onChange=choose; inputs_.onChange=choose;
        directOff_.onClick=[this] { clearConfirmations(); drawState(); };
        connect_.onClick=[this] {
            const auto review=std::exchange(connectReview_,0);
            send(review?Action::connect:Action::reviewConnect,review);
        };
        monitorSwitch_.onClick=[this] {
            const auto review=std::exchange(monitorReview_,0);
            send(review?Action::arm:Action::reviewMonitor,review);
        };
        stop_.onClick=[this] { requestStop(); };
        backing_.onIntent=[this](MacBackingStrip::Intent a,std::size_t frame,bool enabled) {
            send(Action::backing,0,a,frame,enabled);
        };
        drawState();
        worker_=std::jthread([this,safe=juce::Component::SafePointer<MacRackDevicePanel>(this),
                              authorization](std::stop_token stop) {
            runOwner(stop,safe,authorization);
        });
        startTimerHz(4); // presentation expiry only; never reads devices
    }
    ~MacRackDevicePanel() override {
        stopTimer();
        worker_.request_stop();
        wake_.notify_one();
        if (worker_.joinable()) worker_.join();
    }
    void offerBackingPreview(std::shared_ptr<const voxgleam::rack::BackingPreview> wave) {
        // Only accepted preview data from the classic page; never an open,
        // decode, arm or play command. Exclusive workspace forbids offering
        // another source while this device page is still active.
        backing_.selection(std::move(wave));
        drawState();
    }
    void leave() { leaving_=true; requestStop(); }
    [[nodiscard]] bool mayLeave() const noexcept { return leaving_ && !pending_ && !view_.mayStop; }
    void entered() {
        if (!mayLeave()) return;
        leaving_=false;
        clearConfirmations();
        drawState(); // Never restart or select a default on re-entry.
    }
    void resized() override {
        auto r=getLocalBounds().reduced(8);
        auto row=r.removeFromTop(30);
        refresh_.setBounds(row.removeFromLeft(92));
        row.removeFromLeft(6);
        inputs_.setBounds(row.removeFromRight(110));
        row.removeFromRight(6);
        devices_.setBounds(row);
        r.removeFromTop(4);
        format_.setBounds(r.removeFromTop(22));
        timing_.setBounds(r.removeFromTop(19));
        state_.setBounds(r.removeFromTop(24));
        directOff_.setBounds(r.removeFromTop(28));
        auto actions=r.removeFromTop(31);
        stop_.setBounds(actions.removeFromRight(104));
        actions.removeFromRight(6);
        monitorSwitch_.setBounds(actions.removeFromRight(112));
        actions.removeFromRight(6);
        connect_.setBounds(actions.removeFromRight(112));
        r.removeFromTop(5);
        backing_.setBounds(r.removeFromTop(64));
    }
private:
    enum class Action { refresh, select, reviewConnect, connect, reviewMonitor, arm, stop, backing };
    struct Command {
        Action action{};
        Id serial{},revision{},review{};
        std::size_t device{};
        unsigned mic{};
        bool directOff{};
        MacBackingStrip::Intent backingIntent{};
        std::size_t frame{};
        bool enabled{};
        std::shared_ptr<const voxgleam::rack::BackingPreview> wav;
    };
    struct Row { juce::String label; bool selectable{}; };
    struct Update {
        View view;
        Id completed{},revision{},connectReview{},monitorReview{};
        Gate gate{Gate::unknown};
        std::size_t restoredDevice{}; // applies only to replaceRows
        bool replaceRows{},readFailed{};
        std::optional<device_timing::Time> catalogRead,callbackCheck;
        MacBackingStrip::Workflow::View backing;
        std::vector<Row> rows;
    };

    void clearConfirmations() noexcept { connectReview_=0; monitorReview_=0; }
    void requestStop() {
        clearConfirmations();
        directOff_.setToggleState(false,juce::dontSendNotification);
        send(Action::stop);
    }
    void send(Action action,Id review=0,MacBackingStrip::Intent backingIntent={},std::size_t frame=0,bool enabled=false) {
        const bool stopBacking=action==Action::backing && backingIntent==MacBackingStrip::Intent::stop;
        if (action!=Action::stop && (leaving_ || (!stopBacking && pending_))) return;
        {
            const std::lock_guard lock(mutex_);
            if (queued_ && queued_->action==Action::stop && action!=Action::stop) return;
            if ((queued_ || nextSerial_==std::numeric_limits<Id>::max()) && action!=Action::stop && !stopBacking) return;
            if (nextSerial_!=std::numeric_limits<Id>::max()) ++nextSerial_;
            if (action==Action::stop) postedStop_.store(nextSerial_,std::memory_order_release);
            if (stopBacking) postedBackingStop_.store(nextSerial_,std::memory_order_release);
            // Stop displaces a command still waiting to dispatch and disables
            // the controls immediately. It never depends on an old modal.
            queued_=Command{action,nextSerial_,revision_,review,
                static_cast<std::size_t>(devices_.getSelectedId()),
                static_cast<unsigned>(inputs_.getSelectedId()),directOff_.getToggleState(),
                backingIntent,frame,enabled,
                action==Action::backing && backingIntent==MacBackingStrip::Intent::prepare?backing_.selected():nullptr};
        }
        pending_=true; drawState(); wake_.notify_one();
    }
    void runOwner(std::stop_token stop,juce::Component::SafePointer<MacRackDevicePanel> safe,
                  ReadAccess authorization) {
        std::unique_ptr<Monitor> native;
#if VOXGLEAM_ENABLE_MAC_LIVE_RACK && VOXGLEAM_MAC_COREAUDIO_SDK_GATE
        if (authorization) native=voxgleam::rack::core_audio::makeMacDuplexMonitor();
#endif
        Owner owner(native.get());
        MacBackingStrip::Workflow media;
        auto* const port=native?&native->backingPort():nullptr;
        Catalog catalog;
        std::vector<juce::String> names;
        Update report;
        using namespace std::chrono_literals;
        while (!stop.stop_requested()) {
            std::optional<Command> command;
            {
                std::unique_lock lock(mutex_);
                wake_.wait_for(lock,125ms,[this,&stop]{return stop.stop_requested() || queued_.has_value();});
                if (stop.stop_requested()) break;
                command=std::exchange(queued_,std::nullopt);
            }
            const auto now=std::chrono::steady_clock::now();
            try {
                if (command) {
                    const auto& c=*command;
                    report.completed=c.serial;
                    report.connectReview=0;
                    report.monitorReview=0;
                    switch (c.action) {
                        case Action::refresh: {
                            if (owner.view().mayStop) break;
                            report.restoredDevice=0;
                            const auto choice=mac_rack_device::RefreshSelection::capture(owner,c.revision,c.device,c.mic);
                            const auto rev=owner.beginRefresh();
                            const auto readBegan=device_timing::Clock::now();
                            catalog=voxgleam::rack::core_audio::readCatalog(stop);
                            report.readFailed=!owner.acceptCatalog(rev,catalog) ||
                                catalog.summary.status!=voxgleam::rack::InventoryStatus::ok;
                            report.catalogRead=report.readFailed?std::nullopt:std::optional{readBegan};
                            report.rows.clear(); names.clear(); report.replaceRows=true;
                            report.revision=owner.catalogRevision();
                            report.gate=Gate::unknown;
                            const auto count=std::min<std::size_t>(64,owner.displayedDevices());
                            for (std::size_t i=1;i<=count;++i) {
                                auto name=mac_rack_device::verifiedName(catalog.duplex[i-1]);
                                const auto row=owner.routeRow(report.revision,i);
                                auto label=name.isNotEmpty()?name:t("名称未确认");
                                if (!row.selectable) label+=t(" · 不可选");
                                names.push_back(std::move(name));
                                report.rows.push_back({std::move(label),row.selectable});
                            }
                            if (!report.readFailed)
                                report.restoredDevice=choice.retainedOrdinal(owner,rev,report.rows.size());
                            if (report.restoredDevice)
                                report.gate=mac_rack_device::accessGate(catalog,names,report.restoredDevice,authorization);
                            break;
                        }
                        case Action::select:
                            report.gate=owner.select(c.revision,c.device,c.mic)?
                                mac_rack_device::accessGate(catalog,names,c.device,authorization):Gate::unknown;
                            break;
                        case Action::reviewConnect:
                        case Action::connect:
                        case Action::reviewMonitor:
                        case Action::arm: {
                            const auto v=owner.view();
                            const bool connecting=c.action==Action::reviewConnect || c.action==Action::connect;
                            if (c.revision!=owner.catalogRevision() || c.device!=v.displayedDevice ||
                                c.mic!=v.physicalInput || (connecting?!v.mayReviewConnection:!v.mayReviewMonitor)) break;
                            report.gate=mac_rack_device::accessGate(catalog,names,c.device,authorization);
                            const bool confirmed=report.gate==Gate::usable && c.directOff &&
                                c.serial>postedStop_.load(std::memory_order_acquire);
                            if (c.action==Action::reviewConnect) {
                                if (confirmed) report.connectReview=owner.reviewConnection(now);
                            } else if (c.action==Action::connect) {
                                (void)owner.confirmConnection(c.review,confirmed,confirmed,now);
                            } else if (!confirmed) owner.disconnect();
                            else if (c.action==Action::reviewMonitor) report.monitorReview=owner.reviewMonitor(now);
                            else (void)owner.confirmMonitor(c.review,true,now);
                            break;
                        }
                        case Action::stop: media.cancel(); owner.disconnect(); break;
                        case Action::backing: {
                            using I=MacBackingStrip::Intent;
                            using A=voxgleam::rack::core_audio::BackingAction;
                            if (!port || owner.view().phase!=Phase::monitorRequested ||
                                c.serial<=postedStop_.load(std::memory_order_acquire)) break;
                            const auto current=port->backingState();
                            if (!current.key) break;
                            if (c.backingIntent==I::stop) {
                                (void)port->controlBacking(current.key,{A::stop});
                                break;
                            }
                            if (c.serial<=postedBackingStop_.load(std::memory_order_acquire)) break;
                            switch (c.backingIntent) {
                                case I::prepare: (void)media.prepare(*port,c.wav); break;
                                case I::play: (void)port->controlBacking(current.key,{A::play}); break;
                                case I::seek: (void)port->controlBacking(current.key,{A::seek,c.frame}); break;
                                case I::loop: (void)port->controlBacking(current.key,{A::loop,0,c.enabled}); break;
                                default: break;
                            }
                            if (c.serial<=postedBackingStop_.load(std::memory_order_acquire))
                                (void)port->controlBacking(current.key,{A::stop});
                            break;
                        }
                    }
                } else if (owner.view().mayStop) {
                    owner.service(now);
                    report.callbackCheck=owner.view().actualFormatVerified?std::optional{now}:std::nullopt;
                } else continue;
            } catch (...) {
                media.cancel();
                owner.disconnect();
                report.connectReview=0; report.monitorReview=0;
                report.gate=Gate::unknown; report.readFailed=true; report.restoredDevice=0;
            }
            // A stop arriving during a control/native call revokes the
            // session before this command can report success to the shell.
            if (command && command->action!=Action::stop &&
                command->serial<=postedStop_.load(std::memory_order_acquire)) {
                media.cancel();
                owner.disconnect();
                report.connectReview=0;
                report.monitorReview=0;
            }
            report.view=owner.view();
            if (!report.view.actualFormatVerified) report.callbackCheck.reset();
            media.service(report.view.phase==Phase::monitorRequested?port:nullptr);
            report.backing=media.view();
            juce::MessageManager::callAsync([safe,event=report] { if (safe) safe->receive(event); });
            report.replaceRows=false; report.rows.clear();
            report.connectReview=0; report.monitorReview=0;
        }
        media.cancel();
        owner.disconnect();
    }
    void receive(const Update& update) {
        if (update.completed!=nextSerial_) return;
        view_=update.view; gate_=update.gate; readFailed_=update.readFailed; backingView_=update.backing;
        catalogRead_=update.catalogRead; callbackCheck_=update.callbackCheck;
        if (update.replaceRows) {
            revision_=update.revision;
            devices_.clear(juce::dontSendNotification);
            for (std::size_t i=0;i<update.rows.size();++i) {
                const auto key=static_cast<int>(i+1);
                devices_.addItem(juce::String(key)+t("  ")+update.rows[i].label,key);
                devices_.setItemEnabled(key,update.rows[i].selectable);
            }
            devices_.setSelectedId(static_cast<int>(update.restoredDevice),juce::dontSendNotification);
            inputs_.setSelectedId(update.restoredDevice?static_cast<int>(view_.physicalInput):0,juce::dontSendNotification);
        }
        if (pending_) { connectReview_=update.connectReview; monitorReview_=update.monitorReview; }
        pending_=false;
        if (!view_.mayReviewConnection) connectReview_=0;
        if (!view_.mayReviewMonitor) monitorReview_=0;
        if (!view_.mayStop && view_.notice!=Notice::none) directOff_.setToggleState(false,juce::dontSendNotification);
        drawState();
    }
    [[nodiscard]] bool currentSelectionMatches() const noexcept {
        return view_.displayedDevice && view_.physicalInput &&
               static_cast<std::size_t>(devices_.getSelectedId())==view_.displayedDevice &&
               static_cast<unsigned>(inputs_.getSelectedId())==view_.physicalInput;
    }
    void drawTiming() {
        using namespace device_timing;
        const auto now=Clock::now();
        const auto selected=currentSelectionMatches() && !pending_ && !leaving_ && !readFailed_;
        const auto live=selected && view_.actualFormatVerified;
        const auto nominal=selected && !view_.mayStop && !view_.refreshing &&
            (view_.notice==Notice::none || view_.notice==Notice::rejected || view_.notice==Notice::busy);
        const auto observed=live?callbackCheck_:nominal?catalogRead_:std::nullopt;
        const auto value=estimate({live?device_timing::Source::coreAudioVerifiedBlock:nominal?device_timing::Source::coreAudioCatalog:device_timing::Source::none,
                                   view_.rate,view_.frames,revision_,observed},revision_,now);
        const auto stale=nominal && observed && expired(*observed,now,metadataAge);
        presentMac(format_,timing_,view_.physicalInput,value,stale,selected);
    }
    void timerCallback() override { drawTiming(); }
    void drawState() {
        auto status=t("设备未连接");
        if (pending_) status=leaving_?t("正在停止设备…"):t("正在确认…");
        else switch (view_.phase) {
            case Phase::unavailable: status=t("只读候选 · 实时后端未放行"); break;
            case Phase::idle: break;
            case Phase::opening: status=t("正在验证同设备双向回调"); break;
            case Phase::readyMuted: status=t("格式已验证 · 耳返关闭"); break;
            case Phase::monitorRequested: status=t("耳返已请求"); break;
            case Phase::draining: status=t("正在停流 · 未确认释放，禁止重开"); break;
            case Phase::blocked: status=t("设备没有启用 · 请复核后手动重试"); break;
        }
        if (!pending_ && !view_.mayStop) {
            if (view_.notice==Notice::busy || gate_==Gate::busy) status=t("设备被其他进程占用 · 未接管");
            else if (gate_==Gate::denied) status=t("麦克风未授权 · 不会弹出权限请求");
            else if (gate_==Gate::unconfirmedName) status=t("无法明确区分设备 · 保持关闭");
            else if (readFailed_) status=t("设备清单读取失败 · 保持关闭");
            else if (view_.phase!=Phase::unavailable && view_.displayedDevice && gate_==Gate::unknown)
                status=t("授权或设备状态未知 · 保持关闭");
        }
        if (connectReview_) status=t("复核设备、输入和声卡直通后确认连接");
        if (monitorReview_) status=t("检查耳机音量后另行确认开启耳返");
        state_.setText(status,juce::dontSendNotification);
        drawTiming();
        const bool idle=!pending_ && !leaving_ && !view_.mayStop;
        const bool matching=currentSelectionMatches();
        refresh_.setEnabled(idle);
        devices_.setEnabled(idle && devices_.getNumItems()>0);
        inputs_.setEnabled(idle && devices_.getNumItems()>0);
        directOff_.setEnabled(idle && view_.mayReviewConnection && matching);
        connect_.setButtonText(connectReview_?t("确认连接"):t("准备连接"));
        monitorSwitch_.setButtonText(monitorReview_?t("确认开耳返"):t("准备耳返"));
        connect_.setEnabled(idle && view_.mayReviewConnection && gate_==Gate::usable &&
                            matching && directOff_.getToggleState());
        monitorSwitch_.setEnabled(!pending_ && !leaving_ && view_.mayReviewMonitor && gate_==Gate::usable &&
                                  matching && directOff_.getToggleState());
        stop_.setEnabled(view_.mayStop || pending_);
        backing_.show(backingView_,!leaving_ && view_.phase==Phase::monitorRequested,pending_);
    }

    juce::TextButton refresh_,connect_,monitorSwitch_,stop_;
    juce::ComboBox devices_,inputs_;
    juce::ToggleButton directOff_;
    juce::Label state_,format_,timing_;
    std::optional<device_timing::Time> catalogRead_,callbackCheck_;
    MacBackingStrip backing_;
    MacBackingStrip::Workflow::View backingView_;
    std::mutex mutex_;
    std::condition_variable_any wake_;
    std::optional<Command> queued_;
    std::atomic<Id> postedStop_{},postedBackingStop_{};
    View view_{};
    Id nextSerial_{},revision_{},connectReview_{},monitorReview_{};
    Gate gate_{Gate::unknown};
    bool pending_{},leaving_{},readFailed_{};
    std::jthread worker_;
};
}
#endif