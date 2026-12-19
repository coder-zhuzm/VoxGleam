#pragma once

#include "apps/desktop/raw_capture_panel.hpp"
#include <algorithm>
#include <chrono>
#include <vector>

namespace desktop::raw_capture_host {
namespace panel=raw_capture_panel;
namespace cw=panel::capture;
namespace fs=std::filesystem;
using cw::Id;

// A thin binding to the existing platform bridge, not a second workflow,
// device session or recording owner. Bridge supplies view/appear/leave,
// tick, askPermission, refresh/choose, chooseFolder/finishFolder and
// start/stop/cancel. It must independently recheck actual OS permission,
// exact endpoint identity, directory and the exclusive lease before open.
template<class Bridge>
class Host final : public panel::Port, public std::enable_shared_from_this<Host<Bridge>> {
    using Rows=decltype(std::declval<Bridge&>().refresh(true));
    using Row=typename Rows::value_type;
    using Object=decltype(std::declval<Row>().object);

public:
    struct Input {Id catalog{}; Object object{}; unsigned channel{};};
    struct Folder {
        fs::path parent;
        bool explicitlyChosen{}, verifiedLocal{};
    };
    struct Services {
        using InputComplete=std::function<void(std::optional<Input>)>;
        using FolderComplete=std::function<void(Folder)>;
        // Asynchronous presentation only. Deliver on the JUCE message
        // thread. Return an exact opaque row+channel, no guessed fallback.
        std::function<void(Rows,InputComplete)> showInputs;
        std::function<void(FolderComplete)> showFolder;
        std::function<void()> showPrivacySettings;
        // Actual Workbench authority; a flag, stub or an independent lease
        // cannot stand in for exclusive ownership of render and capture.
        std::function<typename Bridge::Lease()> acquireExclusive;
        // Optional preview hint only. acquireExclusive remains authoritative.
        std::function<bool()> captureControlsAvailable{};
    };
    static std::shared_ptr<Host> create(std::shared_ptr<Bridge> bridge,Services services) {
        return std::shared_ptr<Host>(new Host(std::move(bridge),std::move(services)));
    }
    ~Host() override {unmount();}

    void mount() {
        if(!uiThread() || mounted_ || !bridge_ || !bridge_->mayLeave()) return;
        bridge_->appear();
        mounted_=bridge_->view().next!=cw::Need::hidden;
    }
    // Host owner must remain alive and continue tick() until mayRelease().
    // Invalidate both local chooser callbacks BEFORE revoking the bridge.
    // The platform bridge retains native/transport ownership until drained.
    void unmount() noexcept {
        if(!mounted_) return;
        mounted_=false;
        pending_={}; rows_.clear(); name_.clear(); named_={};
        try {bridge_->leave();} catch(...) {
            // Don't make a failed close look idle. Bridge still owns its
            // native session and the outer host tracks mayRelease().
        }
    }
    void tick() {
        if(uiThread() && bridge_ && (mounted_ || !bridge_->mayLeave())) bridge_->tick();
    }
    [[nodiscard]] bool mayRelease() const noexcept {return !mounted_ && (!bridge_ || bridge_->mayLeave());}
    [[nodiscard]] panel::Display snapshot() const override {
        if(!mounted_ || !bridge_) return {};
        auto v=bridge_->view();
        if(pending_.kind!=Chooser::none) {
            v.mayChooseInput=v.mayChooseFolder=v.mayStart=false;
            if(v.permission!=cw::PermissionAction::waiting) v.permission=cw::PermissionAction::none;
        }
        // Missing app wiring is not a capability. Keep the platform
        // observation visible, but disable actions with no real owner.
        if(!services_.showInputs) v.mayChooseInput=false;
        if(!services_.showFolder) v.mayChooseFolder=false;
        if(!services_.acquireExclusive) v.mayStart=false;
        if(services_.captureControlsAvailable && !services_.captureControlsAvailable())
            v.mayStart=v.mayChooseInput=v.mayChooseFolder=false;
        if(!services_.showPrivacySettings && v.permission==cw::PermissionAction::showSystemSettings)
            v.permission=cw::PermissionAction::none;
        return {v,v.input.input && v.input==named_?name_:juce::String{},false};
    }

    void request(panel::Action action,Id seen) override {
        using enum panel::Action;
        if(!uiThread() || !mounted_ || pending_.kind!=Chooser::none || !seen) return;
        const auto v=snapshot().state;
        if(v.version!=seen || v.next==cw::Need::hidden) return;
        try {
            switch(action) {
                case authorize:
                    if(v.permission==cw::PermissionAction::askSystem) (void)bridge_->askPermission(seen,true);
                    break;
                case settings:
                    if(v.permission==cw::PermissionAction::showSystemSettings && services_.showPrivacySettings)
                        services_.showPrivacySettings();
                    break;
                case chooseInput: if(v.mayChooseInput) chooseInputHere(); break;
                case chooseFolder: if(v.mayChooseFolder) chooseFolderHere(seen); break;
                case start: if(v.mayStart) startHere(v); break;
                case stop: if(v.mayStop) (void)bridge_->stop(seen,true); break;
                case cancel:
                    if(v.stage==cw::Stage::opening || v.stage==cw::Stage::recording || v.stage==cw::Stage::stopping)
                        (void)bridge_->cancel(seen,true);
                    break;
                default: break;
            }
        } catch (...) {
            // A failed presenter must not leave an actionable stale dialog.
            // If an open threw midway through setup, close rather than retry.
            if(action==start) unmount();
            else abandonChooser();
        }
    }

private:
    enum class Chooser { none,input,folder };
    struct Pending {Chooser kind{}; Id serial{},version{},picker{};};
    Host(std::shared_ptr<Bridge> bridge,Services services)
        : bridge_(std::move(bridge)),services_(std::move(services)) {}
    [[nodiscard]] static bool uiThread() noexcept {
        const auto* mm=juce::MessageManager::getInstanceWithoutCreating();
        return mm && mm->isThisTheMessageThread();
    }
    [[nodiscard]] Id issue() noexcept {
        return serial_==std::numeric_limits<Id>::max()?0:++serial_;
    }
    [[nodiscard]] bool current(Id serial,Chooser kind) const noexcept {
        return uiThread() && mounted_ && serial && pending_.serial==serial && pending_.kind==kind;
    }
    void abandonChooser() noexcept {
        const auto old=std::exchange(pending_,{});
        rows_.clear();
        if(mounted_ && old.kind==Chooser::folder)
            try {(void)bridge_->finishFolder(old.picker,{},false);} catch(...) {}
    }
    void chooseInputHere() {
        if(!services_.showInputs) return;
        const auto id=issue();
        if(!id) return;
        rows_=bridge_->refresh(true);
        if(rows_.empty()) return;
        pending_={Chooser::input,id,bridge_->view().version,0};
        services_.showInputs(rows_,[weak=this->weak_from_this(),id](std::optional<Input> input){
            // Don't take a strong ref on a non-UI thread. A queued platform
            // callback must never turn into final destruction there.
            if(uiThread()) if(auto self=weak.lock()) self->pickedInput(id,std::move(input));
        });
    }
    void pickedInput(Id id,std::optional<Input> input) {
        if(!current(id,Chooser::input)) return;
        const auto ask=std::exchange(pending_,{});
        auto rows=std::exchange(rows_,{});
        if(!input || bridge_->view().version!=ask.version) return;
        const auto match=std::ranges::find_if(rows,[&](const Row& row){
            return row.catalog==input->catalog && row.object==input->object && input->channel<row.channels;
        });
        if(match==rows.end() || !bridge_->choose(ask.version,input->catalog,input->object,input->channel)) return;
        named_=bridge_->view().input;
        name_=juce::String::fromUTF8(match->name.c_str());
    }
    void chooseFolderHere(Id revision) {
        if(!services_.showFolder) return;
        const auto id=issue();
        if(!id) return;
        const auto picker=bridge_->chooseFolder(revision,true);
        if(!picker) return;
        pending_={Chooser::folder,id,bridge_->view().version,picker};
        services_.showFolder([weak=this->weak_from_this(),id](Folder folder){
            if(uiThread()) if(auto self=weak.lock()) self->pickedFolder(id,std::move(folder));
        });
    }
    void pickedFolder(Id id,Folder folder) {
        if(!current(id,Chooser::folder)) return;
        const auto ask=std::exchange(pending_,{});
        if(bridge_->view().version!=ask.version || !folder.explicitlyChosen) {
            // Clear this exact old chooser; never advance to Record.
            (void)bridge_->finishFolder(ask.picker,{},false);
            return;
        }
        auto path=folder.verifiedLocal && structuralPath(folder.parent)?std::move(folder.parent):fs::path{};
        (void)bridge_->finishFolder(ask.picker,path,true);
    }
    [[nodiscard]] static bool structuralPath(const fs::path& p) {
#ifdef _WIN32
        // UNC and device-namespace paths are not local folder evidence.
        if(p.root_name().native().starts_with(L"\\")) return false;
#endif
        return p.is_absolute() && p==p.lexically_normal() &&
               p.native().find(fs::path::value_type{})==fs::path::string_type::npos;
    }
    void startHere(const cw::View& reviewed) {
        if(!services_.acquireExclusive || !reviewed.input.input || !structuralPath(reviewed.folder)) return;
        const auto id=issue();
        if(!id) return;
        const auto lease=services_.acquireExclusive();
        if(!mounted_ || !lease || !lease->current() || pending_.kind!=Chooser::none) return;
        const auto actual=bridge_->view();
        if(!actual.mayStart || actual.version!=reviewed.version || actual.input!=reviewed.input ||
           actual.folder!=reviewed.folder) return;
        const auto wall=std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        // No filesystem probe or fallback. Bridge checks the new child's
        // canonical parent and refuses any prior entry, including aliases.
        const auto child=reviewed.folder/("Take-"+std::to_string(wall)+"-"+std::to_string(id));
        (void)bridge_->start(reviewed.version,true,child,lease);
    }

    std::shared_ptr<Bridge> bridge_;
    Services services_;
    Rows rows_;
    Pending pending_{};
    cw::raw::Choice named_{};
    juce::String name_;
    Id serial_{};
    bool mounted_{};
};
} // namespace desktop::raw_capture_host
