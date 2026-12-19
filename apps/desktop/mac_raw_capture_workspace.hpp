#pragma once
#if defined(VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL) && VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL
#include "apps/desktop/mac_capture_snapshot_provider.hpp"
#endif
#if (defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) || (defined(VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL) && VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL)
#include "apps/desktop/reviewed_capture_folder.hpp"
#include "core/recording/native_raw_identity.hpp"
#endif
#if defined(VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW) && VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW
#include "apps/desktop/mac_vocal_pair_review_workspace.hpp"
#endif
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
#include "apps/desktop/mac_capture_project_row.hpp"
#if defined(__APPLE__)
#include "apps/desktop/mac_timeline_project_bootstrap.hpp"
#endif
#endif
#include "apps/desktop/raw_capture_host.hpp"
#include "core/recording/mac_capture_bridge.hpp"
#include "core/rack/endpoint_inventory.hpp"
#include <algorithm>
#include <utility>
#ifdef __APPLE__
#include <fcntl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace desktop::mac_capture_app {
using Bridge=voxgleam::recording::mac_capture::Bridge;
using Backend=voxgleam::recording::mac_capture::Backend;
using Row=voxgleam::recording::mac_capture::InputRow;
using InputStatus=voxgleam::recording::mac_capture::InputStatus;
using Host=raw_capture_host::Host<Bridge>;
namespace fs=std::filesystem;
namespace gui=juce;
using Completion=std::function<void()>;
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
namespace projectLink=voxgleam::desktop::mac_capture_project_selection;
#endif
inline gui::String t(const char* text) {return gui::String::fromUTF8(text);}

inline gui::String inputReason(InputStatus status) {
    switch (status) {
        case InputStatus::selectable: return t("设备预检通过。选一个通道；不会启动录音。");
        case InputStatus::identity: return t("设备身份不唯一或已变化，不能确认选择。");
        case InputStatus::transport: return t("此设备类型未接入录音（如虚拟或聚合设备）。");
        case InputStatus::channelCount: return t("录音仅支持 1–32 个输入声道的设备。");
        case InputStatus::unknownRate: return t("系统未报告可核验的输入采样率。");
        case InputStatus::unsupportedRate: return t("当前采样率不支持；录音仅支持 44.1 或 48 kHz。");
        case InputStatus::streamLayout: return t("当前输入不是单一音频流，暂不能录音。");
        case InputStatus::format: return t("当前流格式或缓冲区与录音要求不符。");
        case InputStatus::capturePeriod: return t("双轨试装仅支持 64–2048 帧的固定输入缓冲区。");
        case InputStatus::unreadable: return t("当前输入参数未能核验。请关闭后重新查看。");
        case InputStatus::noInput: return t("本次未检测到输入设备。播放设备不列在这里。");
        case InputStatus::scanFailed: return t("未能读取系统输入目录；不表示没有麦克风。");
    }
    return t("未能核验此输入。");
}

// Workbench-confined mutually exclusive transport. Revoking a permit does
// not drop ownership. Only retention of the actual lease by Bridge decides
// when Analysis can enter again, after the backend's positive drain result.
class Authority final {
    struct State {bool recordingPage{},held{},revoked{};};
    class Token final : public Bridge::TransportLease {
    public:
        explicit Token(std::shared_ptr<State> state):state_(std::move(state)) {}
        ~Token() override {state_->held=false;}
        bool current() const noexcept override {return state_->recordingPage && state_->held && !state_->revoked;}
    private:
        std::shared_ptr<State> state_;
    };
#if defined(VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW) && VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW
    class ReviewToken final : public mac_vocal_pair_review::native::ExclusiveLease {
    public:
        ReviewToken(std::shared_ptr<State> state,const mac_vocal_pair_review::readback::Ticket& take,
                    mac_vocal_pair_review::native::Selection selected) noexcept
            :state_(std::move(state)),take_(take),selection_(selected) {}
        ~ReviewToken() override {state_->held=false;}
        [[nodiscard]] bool current(const mac_vocal_pair_review::readback::Ticket& take,
                                   mac_vocal_pair_review::native::Selection selected) const noexcept override {
            return state_->recordingPage && state_->held && !state_->revoked && take_==take && selection_==selected;
        }
    private:
        std::shared_ptr<State> state_;
        mac_vocal_pair_review::readback::Ticket take_;
        mac_vocal_pair_review::native::Selection selection_;
    };
#endif
public:
    Authority()=default;
    Authority(const Authority&)=delete;
    Authority& operator=(const Authority&)=delete;
    ~Authority() {retire();}
    [[nodiscard]] bool begin() noexcept {
        if (state_->recordingPage || state_->held) return false;
        state_->recordingPage=true;
        state_->revoked=false;
        return true;
    }
    [[nodiscard]] Bridge::Lease acquire() {
        if (!state_->recordingPage || state_->revoked || state_->held) return {};
        auto token=std::make_shared<Token>(state_);
        state_->held=true;
        return token;
    }
    [[nodiscard]] bool idleOnCapturePage() const noexcept {return state_->recordingPage && !state_->revoked && !state_->held;}
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
    [[nodiscard]] bool hasLiveCaptureGrant() const noexcept {
        return state_->recordingPage && !state_->revoked && state_->held;
    }
#endif
#if defined(VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW) && VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW
    [[nodiscard]] std::shared_ptr<const mac_vocal_pair_review::native::ExclusiveLease> acquireReview(
            const mac_vocal_pair_review::readback::Ticket& take,mac_vocal_pair_review::native::Selection selected) {
        if(!idleOnCapturePage() || !take.valid() || !selected.catalog || !selected.object) return {};
        auto token=std::make_shared<ReviewToken>(state_,take,selected);
        state_->held=true;
        return token;
    }
#endif
    void retire() noexcept {state_->recordingPage=false;state_->revoked=true;}
    [[nodiscard]] bool analysisAvailable() const noexcept {return !state_->recordingPage && !state_->held;}
private:
    std::shared_ptr<State> state_=std::make_shared<State>();
};

struct FolderIdentity {
    std::uint64_t device{},node{};
    bool operator==(const FolderIdentity&) const noexcept=default;
};
using InspectFolder=std::function<std::optional<FolderIdentity>(const fs::path&)>;
#ifdef __APPLE__
inline std::optional<FolderIdentity> checkLocalFolder(const fs::path& path) noexcept try {
    std::error_code ec;
    if (!path.is_absolute() || path==path.root_path() || path!=path.lexically_normal() ||
        path!=fs::canonical(path,ec) || ec) return {};
    const auto fd=::open(path.c_str(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if (fd<0) return {};
    struct stat info{};
    struct statfs volume{};
    const bool ok=::fstat(fd,&info)==0 && S_ISDIR(info.st_mode) && info.st_uid==::geteuid() &&
        (info.st_mode&(S_IWGRP|S_IWOTH))==0 && ::fstatfs(fd,&volume)==0 &&
        (volume.f_flags&MNT_LOCAL)!=0 && (volume.f_flags&MNT_RDONLY)==0 &&
        ::faccessat(fd,".",W_OK|X_OK,0)==0;
    ::close(fd);
    if (!ok || !info.st_ino) return {};
    return FolderIdentity{static_cast<std::uint64_t>(info.st_dev),static_cast<std::uint64_t>(info.st_ino)};
} catch (...) {return {};}
#endif

// This replaces the entire rack only in the isolated capture test bundle.
// There is no native rack reader or second capture path in this Workbench.
// No OS-read or device operation is done by constructing the components.
class Workspace final : public gui::Component,private gui::Timer {
public:
#if defined(__APPLE__) && defined(VOXGLEAM_BUILD_MAC_RAW_INPUT) && VOXGLEAM_BUILD_MAC_RAW_INPUT
    explicit Workspace(bool offerSavedPathCopy=false)
#if defined(VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL) && VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL
        : Workspace(voxgleam::recording::mac_capture::makeNativeBackend(
                        [this](const fs::path& folder){return reviewedGrant(folder);}),
                    &checkLocalFolder,true,offerSavedPathCopy) { setupSnapshotPane(); }
#else
        : Workspace(voxgleam::recording::mac_capture::makeNativeBackend(),&checkLocalFolder,
                    true,offerSavedPathCopy) {}
#if defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE
    Workspace(bool offerSavedPathCopy,voxgleam::recording::mac_capture::PrintedVocalProvider printed)
        : Workspace(voxgleam::recording::mac_capture::makeNativeBackend(
                        [this](const fs::path& folder){return reviewedGrant(folder);},std::move(printed)
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
                        ,[this](auto intent,const fs::path&,const auto& exact)
                            -> std::optional<projectLink::link::Context> {
                            if(retiring_ || !exact.explicitlyChosen || !authority_.hasLiveCaptureGrant() ||
                               !linkedProject_.authorized())return {};
                            const auto uuid=projectLink::selectedVolume(exact.directory);
                            return uuid?linkedProject_.record(intent,*uuid):std::nullopt;
                        }
#endif
                        ),
                    &checkLocalFolder,true,offerSavedPathCopy,true
#if defined(VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW) && VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW
                    ,std::make_unique<mac_vocal_pair_review::Output<mac_vocal_pair_review::native::NativeOutputOwner>>()
#endif
                    ) {}
#endif
#endif
#endif
    Workspace(std::unique_ptr<Backend> backend,InspectFolder check,bool nativeDialogs=true,
              bool offerSavedPathCopy=false,bool vocalPair=false
#if defined(VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW) && VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW
              ,std::unique_ptr<mac_vocal_pair_review::OutputPort> reviewOutput={}
#endif
              )
        : inspectFolder_(std::move(check)),nativeDialogs_(nativeDialogs),vocalPair_(vocalPair),
#if (defined(VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL) && VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL) || \
    (defined(VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW) && VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW) || \
    (defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION)
          bridge_(std::make_shared<Bridge>(std::move(backend))),
          host_(Host::create(bridge_,{
#else
          host_(Host::create(std::make_shared<Bridge>(std::move(backend)),{
#endif
              [this](auto rows,auto complete){showInputs(rows,std::move(complete));},
              [this](auto complete){showFolder(std::move(complete));},
              {}, // Manual System Settings guidance only; never launch an external app.
              [this]{return acquire();}
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
              ,[this]{return !vocalPair_ || linkedProject_.authorized();}
#elif defined(VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW) && VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW
              ,[this]{return !review_ || (!review_->hasOutput() && !review_->exportEngaged());}
#endif
          })),
          panel_(host_,offerSavedPathCopy,vocalPair_) {
        addAndMakeVisible(panel_);
        addAndMakeVisible(notice_);
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
        if(vocalPair_) {
            linkedProject_.setComponentID("raw.project.association");
            linkedProject_.mayChange=[this] {return linkMayChange();};
            linkedProject_.onGateChanged=[this] {panel_.retireRecordGesture();panel_.refresh();};
#if defined(__APPLE__)
            linkedProject_.openExisting=[](std::stop_token stop) {
                return voxgleam::desktop::mac_timeline_project_bootstrap::run(projectLink::boot::Action::openExisting,stop);
            };
#endif
            addAndMakeVisible(linkedProject_);
        }
#endif
        notice_.setComponentID("raw.workspace-note");
        notice_.setFont(gui::Font(gui::FontOptions(13.f)));
        notice_.setColour(gui::Label::textColourId,gui::Colour::fromRGB(175,196,188));
        notice_.setMinimumHorizontalScale(.85f);
        setNote(t(vocalPair_?"双轨试装 · 不播放、不监听。":"录音测试 · 仅原始干声，不播放、不启用监听。"));
#if defined(VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW) && VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW
        if(vocalPair_ && reviewOutput) {
            review_=std::make_unique<mac_vocal_pair_review::Workspace>(bridge_,std::move(reviewOutput),
                [this]{return reviewEligible();},[this](const auto& take,auto selected){
                    if(!reviewEligible()) return std::shared_ptr<const mac_vocal_pair_review::native::ExclusiveLease>{};
                    const auto saved=bridge_->savedVocalPairSummary(take.savedVersion);
                    if(!saved || saved->intent!=take.intent || saved->lease!=take.lease)
                        return std::shared_ptr<const mac_vocal_pair_review::native::ExclusiveLease>{};
                    return authority_.acquireReview(take,selected);
                }
#if defined(VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW
                ,[this](const auto& take)->Bridge::Lease {return acquireExport(take);}
#endif
#if defined(VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW
                ,[this](const auto& take)->Bridge::Lease {return acquireExport(take);}
#endif
                );
            addChildComponent(*review_);
            setNote(t("录后回听另需手选输出；录音时不播放、不监听。"));
        }
#endif
    }
    ~Workspace() override {
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
        linkedProject_.leave();
#endif
#if defined(VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL) && VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL
        leaveSnapshotPane();
#endif
#if (defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) || (defined(VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL) && VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL)
        heldFolder_.reset();
#endif
        stopTimer();
#if defined(VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW
        if(review_) review_->revokeWhole();
#endif
        authority_.retire();
        host_->unmount();
        dismissChoosers();
    }
    // Owned by the existing Workbench. Check the real current Analysis
    // close state on entry AND just before each fresh Record grant.
    std::function<bool()> analysisReleased;
    std::function<void(voxgleam::rack::PanelState)> onStateChanged;
    [[nodiscard]] bool allowsAnalysis() const noexcept {
        return authority_.analysisAvailable() && host_->mayRelease() && !retiring_ && !chooser_ && !inputs_;
    }
    [[nodiscard]] bool armEnabled() const noexcept {return false;} // no monitoring path in this bundle
    [[nodiscard]] voxgleam::rack::PanelState state() const noexcept {
        return allowsAnalysis()?voxgleam::rack::PanelState::disconnected:voxgleam::rack::PanelState::occupied;
    }
    [[nodiscard]] bool enteredRack(bool outputClosed) {
        if (!outputClosed || !analysisReleased || !analysisReleased() || !authority_.begin()) return false;
        host_->mount();
        if (host_->mayRelease()) {authority_.retire(); return false;}
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
        if(vocalPair_ && !linkedProject_.enter()) {
            host_->unmount();authority_.retire();return false;
        }
#endif
        setNote(t(vocalPair_?"原始干声 + 机架湿声 · 不包含伴奏、监听或停止后的尾音。":
            "仅录制原始干声。若系统拒绝，请在「隐私与安全性 → 麦克风」手动设置。"));
        startTimerHz(20);
#if defined(VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW) && VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW
        if(review_) review_->enter();
#endif
        panel_.refresh();
        return true;
    }
    void explainVocalPrintBlocked() {
        setNote(t("无法录制双轨：请确认机架安全停用，并旁通或移除第三方插件。"));
    }
    void requestAnalysis(Completion action) { beginDeparture(false,std::move(action)); }
    void requestQuit(Completion action) { beginDeparture(true,std::move(action)); }
    void resized() override {
        auto area=getLocalBounds().reduced(10,7);
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
        if(vocalPair_)linkedProject_.setBounds(area.removeFromTop(35));
#endif
#if defined(VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW) && VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW
        if(review_ && review_->isVisible()) {
            review_->setBounds(area.removeFromBottom(88));
            panel_.setBounds(area);
            notice_.setBounds({});
            return;
        }
#endif
        auto foot=area.removeFromBottom(30);
#if defined(VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL) && VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL
        if (snapshotToggle_.isVisible()) snapshotToggle_.setBounds(foot.removeFromRight(135));
        if (snapshotPane_) snapshotPane_->setBounds(area);
#endif
        notice_.setBounds(foot);
        panel_.setBounds(area);
    }

private:
#if (defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) || (defined(VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL) && VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL)
    [[nodiscard]] bool needsPinnedFolder() const noexcept {
#if defined(VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL) && VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL
        return vocalPair_ || bool(snapshotProvider_);
#else
        return vocalPair_;
#endif
    }
    using Grant=voxgleam::recording::native_raw_identity::FolderGrant;
    [[nodiscard]] std::optional<Grant> reviewedGrant(const fs::path& folder) const {
        if(!needsPinnedFolder() || !heldFolder_ || retiring_ || !isShowing() || !selectedFolder_ ||
           selectedFolder_->path!=folder) return {};
        const auto fd=heldFolder_->borrow(folder,heldFolderEpoch_);
        return fd?std::optional<Grant>{Grant{*fd,true}}:std::nullopt;
    }
#endif
#if defined(VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL) && VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL
    [[nodiscard]] bool snapshotScope() const {
        return !retiring_ && isShowing() && !chooser_ && !inputs_ &&
            analysisReleased && analysisReleased() && bridge_->mayLeave();
    }
    void setupSnapshotPane() {
        snapshotProvider_=std::make_shared<CaptureSnapshotProvider>(bridge_,[this]{return snapshotScope();});
        snapshotToggle_.setComponentID("raw.snapshot.toggle");
        addChildComponent(snapshotToggle_);
        snapshotToggle_.onClick=[this] {
            if(snapshotPane_) { leaveSnapshotPane(); updateSnapshotPane(); return; }
            const auto version=bridge_->view().version;
            if(!snapshotScope() || snapshotVisit_==std::numeric_limits<std::uint64_t>::max() ||
               !snapshotProvider_->enter({version,++snapshotVisit_})) return;
            try {
                snapshotPane_=std::make_unique<transient::Panel>(snapshotProvider_);
                panel_.setVisible(false);
                addAndMakeVisible(*snapshotPane_);
            } catch(...) { leaveSnapshotPane(); }
            updateSnapshotPane();
        };
    }
    void leaveSnapshotPane() {
        if(snapshotPane_) {
            snapshotPane_->close();
            snapshotPane_.reset();
            panel_.setVisible(true);
        }
        if(snapshotProvider_) snapshotProvider_->retire();
    }
    void updateSnapshotPane() {
        if(!snapshotProvider_) return;
        if(snapshotPane_) {
            snapshotPane_->refresh();
            if(!snapshotProvider_->current()) leaveSnapshotPane();
        }
        const bool show=snapshotPane_ ||
            (snapshotScope() && bridge_->savedIdentityAvailable(bridge_->view().version));
        snapshotToggle_.setButtonText(t(snapshotPane_?"返回录音":"录音诊断"));
        if(snapshotToggle_.isVisible()!=show) snapshotToggle_.setVisible(show);
        resized();
    }
#endif
    using Stage=raw_capture_panel::capture::Stage;
    struct VerifiedFolder {fs::path path;FolderIdentity identity;};
    void setNote(const gui::String& text) {notice_.setText(text,gui::dontSendNotification);notice_.setTooltip(text);}
#if defined(VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW) && VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW
    [[nodiscard]] bool reviewEligible() const noexcept try {
        return !retiring_ && isShowing() && !chooser_ && !inputs_ && bridge_->mayLeave() &&
               analysisReleased && analysisReleased();
    } catch(...) {return false;}
#endif
#if defined(VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW) && VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW
    [[nodiscard]] Bridge::Lease acquireExport(const mac_vocal_pair_review::readback::Ticket& take) {
        if(!reviewEligible()) return {};
        const auto saved=bridge_->savedVocalPairSummary(take.savedVersion);
        if(!saved || saved->intent!=take.intent || saved->lease!=take.lease) return {};
        return authority_.acquire(); // held until result consumed on UI
    }
#endif
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
    [[nodiscard]] bool linkMayChange() const noexcept try {
        if(retiring_ || !authority_.idleOnCapturePage() || !isShowing() || chooser_ || inputs_ ||
           !analysisReleased || !analysisReleased() || !bridge_->mayLeave())return false;
        const auto stage=bridge_->view().stage;
        return stage==Stage::idle || stage==Stage::saved || stage==Stage::failed;
    } catch(...) {return false;}
#endif
    [[nodiscard]] Bridge::Lease acquire() {
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
        if(vocalPair_ && !linkedProject_.authorized())return {};
#endif
        if (retiring_ || !isShowing() || !analysisReleased || !analysisReleased() ||
            !selectedFolder_ || !inspectFolder_ ||
            host_->snapshot().state.folder!=selectedFolder_->path) return {};
        if (inspectFolder_(selectedFolder_->path)!=selectedFolder_->identity) {
            selectedFolder_.reset();
            setNote(t("所选保存目录已变化。请重新选择本机私有目录。"));
            return {};
        }
        return authority_.acquire();
    }
    void dismissChoosers() {
        ++chooserEpoch_;
        chooser_.reset();
        if (auto* dialog=inputs_.getComponent()) {
            inputs_=nullptr;
            dialog->exitModalState(0);
        }
    }
    void beginDeparture(bool quitting,Completion action) {
        if (!action) return;
#if (defined(VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW) || \
    (defined(VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW) && VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW)
        if(review_ && review_->exportBusy()) {
            setNote(t("正在另存湿声，等完成后再切页或退出。"));
            return;
        }
#endif
#if defined(VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL) && VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL
        leaveSnapshotPane();
#endif
        if (retiring_) {
            if (quitting && !quitPending_) {quitPending_=true;done_=std::move(action);}
            return;
        }
        if (allowsAnalysis()) {action();return;}
        const auto stage=host_->snapshot().state.stage;
        if (stage==Stage::opening || stage==Stage::recording || stage==Stage::stopping) {
            // Never silently discard a live take when the user switches tabs
            // or clicks close, or release Analysis while Save is pending.
            setNote(t("请先停止并保存，或取消本次录音。确认结束后再切页或退出。"));
            return;
        }
        retiring_=true;quitPending_=quitting;done_=std::move(action);
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
        linkedProject_.leave();
#endif
        authority_.retire();
#if defined(VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW) && VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW
        if(review_) review_->depart(); // canceled read, one explicit Back-driven stop, retain unknown closure
#endif
        host_->unmount(); // revoke chooser and exact recording intent first
        dismissChoosers();
        selectedFolder_.reset();
#if (defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) || (defined(VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL) && VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL)
        heldFolder_.reset(); heldFolderEpoch_=0;
#endif
        setNote(t("等待录音关闭和文件处理结束…"));
        startTimerHz(20);
        timerCallback();
    }
    void timerCallback() override {
        host_->tick();
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
        if(vocalPair_) {
            const auto view=bridge_->view();
            linkedProject_.recordReceipt(bridge_->savedLinkedWrite(view.version),view.stage==Stage::saved,
                                         bridge_->mayLeave() && authority_.idleOnCapturePage());
        }
#endif
#if defined(VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW) && VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW
        if(review_) {
            const auto show=review_->shouldShow();
            if(show!=review_->isVisible()) {review_->setVisible(show);resized();}
            review_->tick();
        }
#endif
        panel_.refresh();
#if defined(VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL) && VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL
        updateSnapshotPane();
#endif
        if (!retiring_ || !host_->mayRelease() || !authority_.analysisAvailable()) return;
        stopTimer();
        retiring_=quitPending_=false;
        auto action=std::exchange(done_,{});
        if (action) action(); // may delete the whole Workbench
    }

    // Two selections, no default device or channel. Each row remains
    // tied to its original opaque identity and catalog until Host rechecks.
    void showInputs(const std::vector<Row>& rows,Host::Services::InputComplete complete) {
        struct Fields : gui::Component {
            gui::ComboBox input,channel;
            gui::Label reason;
            void explain(const gui::String& text) {
                reason.setText(text,gui::dontSendNotification);
                reason.setTooltip(text);
            }
            Fields() {
                addAndMakeVisible(input);addAndMakeVisible(channel);addAndMakeVisible(reason);
                reason.setComponentID("raw.input-dialog-status");
                reason.setMinimumHorizontalScale(.84f);
                reason.setFont(gui::Font(gui::FontOptions(13.f)));
                input.setComponentID("raw.input-dialog-device");
                channel.setComponentID("raw.input-dialog-channel");
                input.setTitle(t("输入设备"));channel.setTitle(t("录制通道"));
                input.setTextWhenNothingSelected(t("请选择输入设备"));
                channel.setTextWhenNothingSelected(t("请选择录制通道"));
                channel.setEnabled(false);setSize(510,105);
            }
            void resized() override {
                auto r=getLocalBounds();
                input.setBounds(r.removeFromTop(31));r.removeFromTop(8);channel.setBounds(r.removeFromTop(31));
                reason.setBounds(r.withTrimmedTop(4));
            }
        };
        if (retiring_ || !isShowing() || rows.empty() || inputs_ || chooser_) {complete({});return;}
        auto choices=std::make_shared<Fields>();
        auto dialog=std::make_unique<gui::AlertWindow>(t("选录制输入"),
            t("查看输入的当前状态。应用不会改变设备、采样率或系统默认设置。"),
            gui::MessageBoxIconType::NoIcon,this);
        dialog->setComponentID("raw.input-dialog");
        auto snapshot=std::make_shared<const std::vector<Row>>(rows);
        const auto allNoDevices=rows.size()==1 &&
            (rows.front().status==InputStatus::noInput || rows.front().status==InputStatus::scanFailed);
        const auto anySelectable=std::any_of(rows.begin(),rows.end(),[](const auto& row){return row.selectable();});
        if (allNoDevices) {
            choices->input.setEnabled(false);
            choices->input.setTextWhenNothingSelected(t("没有可选输入"));
            choices->explain(inputReason(rows.front().status));
        } else {
            choices->explain(anySelectable?t("选择输入及通道；不会自动录音。"):
                t("当前没有兼容输入。选中一项可查看原因。"));
            for (std::size_t i=0;i<rows.size();++i) {
                auto name=gui::String::fromUTF8(rows[i].name.c_str()).removeCharacters("\r\n\t").trim().substring(0,70);
                if (name.isEmpty()) name=t("未命名输入");
                auto label=gui::String(int(i+1))+"  "+name+(rows[i].rate?
                    "  · "+gui::String(rows[i].rate)+" Hz":t("  · 采样率未知"));
                if (!rows[i].selectable()) label+=t("  · 不可录");
                choices->input.addItem(label,static_cast<int>(i+1));
            }
        }
        dialog->addCustomComponent(choices.get());
        dialog->addButton(t("取消"),0,gui::KeyPress(gui::KeyPress::escapeKey));
        dialog->addButton(t("确认输入"),1);
        auto* accept=dialog->getButton(t("确认输入"));
        accept->setEnabled(false);
        auto* form=choices.get(); // owned by ModalItem until after window deletion
        choices->input.onChange=[form,accept,snapshot]{
            form->channel.clear(gui::dontSendNotification);
            const auto i=form->input.getSelectedId();
            const auto* row=i>0 && std::size_t(i)<=snapshot->size()?&(*snapshot)[std::size_t(i-1)]:nullptr;
            const auto n=row && row->selectable()?row->channels:0;
            if (row) form->explain(inputReason(row->status));
            for (unsigned c=1;c<=n;++c)
                form->channel.addItem(t("通道 ")+gui::String(c),static_cast<int>(c));
            form->channel.setEnabled(n!=0);
            accept->setEnabled(false);
        };
        choices->channel.onChange=[form,accept,snapshot]{
            const auto row=form->input.getSelectedId(),channel=form->channel.getSelectedId();
            const auto* current=row>0 && std::size_t(row)<=snapshot->size()?&(*snapshot)[std::size_t(row-1)]:nullptr;
            accept->setEnabled(current && current->selectable() && channel>0 &&
                               static_cast<unsigned>(channel)<=current->channels);
        };
        const auto epoch=++chooserEpoch_;
        inputs_=dialog.get();
        dialog.release()->enterModalState(true,gui::ModalCallbackFunction::create(
            [safe=SafePointer<Workspace>(this),epoch,choices,snapshot,complete=std::move(complete)](int choice) mutable {
                if (!safe || safe->chooserEpoch_!=epoch || safe->retiring_ || !safe->isShowing()) return;
                safe->inputs_=nullptr;
                const auto row=choices->input.getSelectedId(),channel=choices->channel.getSelectedId();
                if (choice==1 && row>0 && std::size_t(row)<=snapshot->size() && channel>0) {
                    const auto& exact=(*snapshot)[std::size_t(row-1)];
                    if (exact.selectable() && static_cast<unsigned>(channel)<=exact.channels) {
                        complete(Host::Input{exact.catalog,exact.object,static_cast<unsigned>(channel-1)});
                        if (safe) {
                            if (!safe->host_->snapshot().state.input.input)
                                safe->setNote(t("输入未确认。设备或格式可能有变化，请重新选麦克风。"));
                            safe->panel_.refresh();
                        }
                        return;
                    }
                }
                complete({});
                if (safe) safe->panel_.refresh();
            }),true);
    }
    void showFolder(Host::Services::FolderComplete complete) {
        if (retiring_ || !isShowing() || chooser_ || inputs_) {complete({});return;}
        const auto epoch=++chooserEpoch_;
        chooser_=std::make_unique<gui::FileChooser>(t("选择会保存新录音的本机私有目录"),
                                                   gui::File{},gui::String{},nativeDialogs_);
        chooser_->launchAsync(gui::FileBrowserComponent::openMode|gui::FileBrowserComponent::canSelectDirectories,
            [safe=SafePointer<Workspace>(this),epoch,complete=std::move(complete)](const gui::FileChooser& dialog) mutable {
                if (!safe || safe->chooser_.get()!=&dialog || safe->chooserEpoch_!=epoch) return;
                const auto selected=dialog.getResult();
#if (defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) || (defined(VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL) && VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL)
                std::shared_ptr<ReviewedCaptureFolder> held;
                const bool reviewedDialog=safe->nativeDialogs_
#if (defined(VOXGLEAM_BUILD_PAIRED_REVIEW_GUI_FIXTURE) && VOXGLEAM_BUILD_PAIRED_REVIEW_GUI_FIXTURE) || \
    (defined(VOXGLEAM_BUILD_PAIRED_EXPORT_GUI_FIXTURE) && VOXGLEAM_BUILD_PAIRED_EXPORT_GUI_FIXTURE) || \
    (defined(VOXGLEAM_BUILD_WHOLE_WET_EXPORT_GUI_FIXTURE) && VOXGLEAM_BUILD_WHOLE_WET_EXPORT_GUI_FIXTURE)
                    || bool(safe->review_) // synthetic host still needs explicit chooser plus a real private pin
#endif
                    ;
                if(safe->needsPinnedFolder() && reviewedDialog && !safe->retiring_ &&
                   safe->isShowing() && selected!=gui::File{}) {
                    try {
                        const fs::path chosen(reinterpret_cast<const char8_t*>(selected.getFullPathName().toRawUTF8()));
                        auto grant=ReviewedCaptureFolder::pin(chosen,epoch,true);
                        if(grant) held=std::make_shared<ReviewedCaptureFolder>(std::move(*grant));
                    } catch(...) {}
                }
                gui::MessageManager::callAsync([safe,epoch,selected,complete=std::move(complete),
                                               held=std::move(held)]() mutable {
#else
                gui::MessageManager::callAsync([safe,epoch,selected,complete=std::move(complete)]() mutable {
#endif
                    if (!safe || safe->chooserEpoch_!=epoch || safe->retiring_ || !safe->isShowing() || !safe->chooser_) return;
                    safe->chooser_.reset();
                    if (selected==gui::File{}) {complete({});return;}
                    // Mac JUCE File paths are UTF-8. Do not canonicalize an
                    // alias into a different folder than the user selected.
                    const fs::path path(reinterpret_cast<const char8_t*>(selected.getFullPathName().toRawUTF8()));
                    auto verified=safe->inspectFolder_?safe->inspectFolder_(path):std::nullopt;
#if (defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) || (defined(VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL) && VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL)
                    if(safe->needsPinnedFolder()) {
                        if(!held || !held->borrow(path,epoch)) verified.reset();
                        safe->heldFolder_=verified?std::move(held):nullptr;
                        safe->heldFolderEpoch_=verified?epoch:0;
                        if(!verified) safe->setNote(t("此试装路径要求本机 APFS 私有目录（0700、无扩展 ACL）。"));
                    }
#endif
                    if (verified) {
                        safe->selectedFolder_=VerifiedFolder{path,*verified};
                        safe->setNote(t(safe->vocalPair_?"点击「开始双轨录音」后才打开所选输入，使用机架当前已保存的内置设置。":
                            "当前只录制干声。点击「开始录音」才会打开所选输入。"));
                    } else {
                        safe->selectedFolder_.reset();
#if (defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) || (defined(VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL) && VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL)
                        if(!safe->needsPinnedFolder())
#endif
                            safe->setNote(t("请选择本机、可写、由你拥有且不对其他用户开放写入的目录。"));
                    }
                    complete({path,true,verified.has_value()});
                    if (safe) safe->panel_.refresh();
                });
            });
    }

    Authority authority_;
    InspectFolder inspectFolder_;
    bool nativeDialogs_{},vocalPair_{};
    std::optional<VerifiedFolder> selectedFolder_;
#if (defined(VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL) && VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL) || \
    (defined(VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW) && VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW) || \
    (defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION)
    std::shared_ptr<Bridge> bridge_;
#endif
    std::shared_ptr<Host> host_;
#if (defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) || (defined(VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL) && VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL)
    std::shared_ptr<ReviewedCaptureFolder> heldFolder_;
    std::uint64_t heldFolderEpoch_{};
#endif
#if defined(VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL) && VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL
    std::uint64_t snapshotVisit_{};
    std::shared_ptr<CaptureSnapshotProvider> snapshotProvider_;
    std::unique_ptr<transient::Panel> snapshotPane_;
    gui::TextButton snapshotToggle_;
#endif
    raw_capture_panel::RawCapturePanel panel_;
#if defined(VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW) && VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW
    std::unique_ptr<mac_vocal_pair_review::Workspace> review_;
#endif
    gui::Label notice_;
    std::unique_ptr<gui::FileChooser> chooser_;
    SafePointer<gui::AlertWindow> inputs_;
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
    projectLink::Row linkedProject_;
#endif
    Completion done_;
    std::uint64_t chooserEpoch_{};
    bool retiring_{},quitPending_{};
};
}
