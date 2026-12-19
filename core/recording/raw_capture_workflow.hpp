#pragma once
#include "core/recording/raw_input_take.hpp"

namespace voxgleam::recording::capture_workflow {
namespace raw=raw_input;
using Id=raw::Id;

enum class Platform { mac, windows };
enum class Access { unknown, notDetermined, denied, restricted, granted };
enum class Stage { idle, opening, recording, stopping, aborting, saved, failed };
enum class PermissionAction { none, askSystem, showSystemSettings, waiting };
enum class Need { hidden, permission, input, destination, confirm, busy };
struct Permission {
    Id revision{};
    Access access{};
};

struct View {
    Id version{};
    Need next{};
    Stage stage{};
    Access access{};
    PermissionAction permission{};
    raw::Choice input{};
    std::filesystem::path folder, publishedRaw;
    bool mayChooseFolder{}, mayChooseInput{}, mayStart{}, mayStop{};
    std::filesystem::path publishedVocalPair; // exact directory only, not a reopen grant
};
struct Start {
    Id intent{}, permissionRevision{};
    raw::Choice input;
    std::filesystem::path parent; // owner verifies the exact directory again, never a default
};
struct Cancel { Id intent{}; };

// Presentation-thread contract only. No TCC/Windows calls, chooser, files,
// or stream operations here. Only a platform owner may supply current OS
// permission observations or assert that a folder/endpoint came from its
// fresh exact UI choice. The owner must re-read each before a native open,
// preserve its exclusive input lease, and route Cancel to revoke/close.
class Workflow final {
public:
    explicit Workflow(Platform platform,bool nativeEnabled=false,
                      raw::RecordingKind kind=raw::RecordingKind::rawOnly) noexcept
        : platform_(platform),enabled_(nativeEnabled),kind_(kind) {}

    void appear() noexcept {
        if(enabled_ && !visible_) {visible_=true; bump();}
    }
    [[nodiscard]] std::optional<Cancel> disappear() noexcept {
        if(!visible_) return {};
        visible_=false; ask_=picker_=0; input_={}; folder_.clear(); published_.clear();
        const auto abort=abortActive();
        if(!busy()) stage_=Stage::idle;
        bump(); return abort;
    }

    // Only direct clicks on the permission action can return a prompt id.
    // Returning a token is never permission to start or open an input.
    [[nodiscard]] Id askPermission(Id seen,bool pressed) noexcept {
        if(!current(seen) || !pressed || permissionAction()!=PermissionAction::askSystem) return 0;
        ask_=nextId();
        bump(); return ask_;
    }
    bool finishPermission(Id request,Permission osReread) noexcept {
        if(!visible_ || !request || request!=ask_ || osReread.revision<=permission_.revision) return false;
        ask_=0; permission_=osReread;
        bump(); return true;
    }
    bool dismissPermission(Id request) noexcept {
        if(!request || request!=ask_) return false;
        ask_=0; bump(); return true;
    }
    [[nodiscard]] std::optional<Cancel> observePermission(Permission fresh) noexcept {
        if(!fresh.revision || fresh.revision<=permission_.revision) return {};
        const auto changed=fresh.access!=permission_.access;
        permission_=fresh;
        if(!changed) return {};
        if(fresh.access!=Access::notDetermined) ask_=0;
        const auto abort=fresh.access!=Access::granted?abortActive():std::nullopt;
        bump(); return abort; // caller must revoke a returned intent, not only change labels
    }
    // Authoritative catalog invalidation, for instance unplug or a new
    // incarnation. It does not pick a replacement or infer a default.
    [[nodiscard]] std::optional<Cancel> forgetInput(const raw::Choice& stale) noexcept {
        if(!input_.input || input_!=stale) return {};
        input_={};
        const auto abort=abortActive();
        bump(); return abort;
    }
    bool chooseInput(Id seen,const raw::Observation& verified) noexcept {
        if(!current(seen) || busy() || !usable(verified.input) ||
           !verified.available || !verified.nativePlanarFloat32) return false;
        input_=verified.input; clearReceipt(); bump(); return true;
    }
    [[nodiscard]] Id chooseFolder(Id seen,bool pressed) noexcept {
        if(!current(seen) || busy() || picker_ || !pressed) return 0;
        picker_=nextId(); bump(); return picker_;
    }
    bool finishFolder(Id request,const std::filesystem::path& exactLocalParent,
                      bool explicitSelection,bool localAndChecked) {
        if(!visible_ || !request || request!=picker_ || busy()) return false;
        picker_=0; bump();
        if(!explicitSelection) return false;
        if(!localAndChecked || !exactLocalParent.is_absolute() ||
           exactLocalParent!=exactLocalParent.lexically_normal()) {
            folder_.clear(); clearReceipt(); return false;
        }
        folder_=exactLocalParent; clearReceipt(); return true;
    }

    [[nodiscard]] bool currentSavedVersion(Id seen) const noexcept {
        return current(seen) && stage_==Stage::saved && permission_.access==Access::granted;
    }

    [[nodiscard]] View view() const {
        const auto allowed=visible_ && version_;
        const auto available=allowed && !busy();
        const auto next=!allowed?Need::hidden:busy()?Need::busy:
           permission_.access!=Access::granted?Need::permission:!input_.input?Need::input:
           (folder_.empty() || picker_)?Need::destination:Need::confirm;
        return {version_,next,stage_,permission_.access,permissionAction(),input_,folder_,
                kind_==raw::RecordingKind::rawOnly?published_:std::filesystem::path{},
                available && !picker_,available,next==Need::confirm && !ask_,allowed && stage_==Stage::recording,
                kind_==raw::RecordingKind::rawAndPrintedVocal?published_:std::filesystem::path{}};
    }

    // Called only on the separate Record button's current activation. A
    // stale view / picker / permission observation never authorizes an open.
    [[nodiscard]] std::optional<Start> record(Id seen,bool pressed,const raw::Observation& rechecked,
                                               Permission osReread) {
        if(!current(seen) || !pressed || busy() || ask_ || picker_ || folder_.empty() ||
           permission_.access!=Access::granted || osReread.access!=Access::granted ||
           !osReread.revision || osReread.revision<permission_.revision ||
           !usable(input_) || input_!=rechecked.input || !rechecked.available ||
           !rechecked.existingSystemPermission || !rechecked.nativePlanarFloat32) return {};
        const auto id=nextId();
        if(!id) return {};
        Start pending{id,osReread.revision,input_,folder_};
        permission_=osReread; intent_=id; stage_=Stage::opening; published_.clear(); bump();
        return pending;
    }
    // Owner reply only after the exact source was opened; an old "started"
    // reply cannot resurrect a retired or a newer intent.
    bool started(Id request) noexcept {
        if(!request || intent_!=request || stage_!=Stage::opening) return false;
        stage_=Stage::recording; bump(); return true;
    }
    [[nodiscard]] Id stop(Id seen,bool pressed) noexcept {
        if(!current(seen) || !pressed || stage_!=Stage::recording) return 0;
        stage_=Stage::stopping; bump(); return intent_;
    }

    [[nodiscard]] std::optional<Cancel> cancel(Id seen,bool pressed) noexcept {
        if(!current(seen) || !pressed) return {};
        const auto abort=abortActive();
        if(abort) bump();
        return abort;
    }

    // Owner confirms this same registration is drained. On failure or abort
    // never surface a saved path from the last attempt. This isn't a file
    // signature or sandbox; the folder/receipt are from the exact local owner.
    bool closed(Id request,raw::Drain proof,const raw::Finished& done,const std::filesystem::path& directory) {
        if(!request || request!=intent_ || !busy() || proof!=raw::Drain::closedAndDrained) return false;
        const bool saved=stage_==Stage::stopping && visible_ && permission_.access==Access::granted &&
           done.kind==kind_ && done.lease && done.completion==raw::Phase::sealed &&
           done.writer.status==TakeStatus::published &&
           done.writer.frames && done.endFrame>=done.firstFrame && done.writer.frames==done.endFrame-done.firstFrame &&
           directory.is_absolute() && directory==directory.lexically_normal() && directory.parent_path()==folder_;
        published_=saved?(kind_==raw::RecordingKind::rawOnly?directory/"raw.wav":directory):std::filesystem::path{};
        stage_=saved?Stage::saved:visible_?Stage::failed:Stage::idle;
        intent_=0; bump(); return true;
    }
private:
    [[nodiscard]] bool busy() const noexcept {
        return stage_==Stage::opening || stage_==Stage::recording ||
               stage_==Stage::stopping || stage_==Stage::aborting;
    }
    void clearReceipt() noexcept {published_.clear(); stage_=Stage::idle;}
    [[nodiscard]] std::optional<Cancel> abortActive() noexcept {
        if(!busy() || stage_==Stage::aborting) return {};
        stage_=Stage::aborting;
        return Cancel{intent_};
    }
    [[nodiscard]] bool current(Id seen) const noexcept {return visible_ && seen && seen==version_;}
    [[nodiscard]] PermissionAction permissionAction() const noexcept {
        if(!visible_ || !version_ || busy() || permission_.access==Access::granted) return PermissionAction::none;
        if(ask_) return PermissionAction::waiting;
        if(platform_==Platform::mac && permission_.access==Access::notDetermined)
            return PermissionAction::askSystem;
        return PermissionAction::showSystemSettings;
    }
    [[nodiscard]] static bool usable(raw::Choice input) noexcept {
        return input.input && input.incarnation && input.catalog &&
               (input.rate==44100 || input.rate==48000) && input.channels &&
               input.channels<=32 && input.monoChannel<input.channels;
    }
    [[nodiscard]] Id nextId() noexcept {
        if(issued_==std::numeric_limits<Id>::max()) return 0;
        return ++issued_;
    }
    void bump() noexcept {if(version_==std::numeric_limits<Id>::max()) version_=0; else if(version_) ++version_;}

    Platform platform_;
    bool enabled_{},visible_{};
    raw::RecordingKind kind_{};
    Id version_{1},issued_{},ask_{},picker_{},intent_{};
    Stage stage_{Stage::idle};
    Permission permission_{};
    raw::Choice input_{};
    std::filesystem::path folder_,published_;
};
} // namespace voxgleam::recording::capture_workflow
