// SPDX-License-Identifier: MIT
#pragma once

#include "core/recording/windows_input_handoff.hpp"
#include "core/recording/windows_mic_consent_candidate.hpp"
#include <algorithm>
#include <limits>
#include <string_view>

namespace desktop::win_reviewed_pair_presenter {
namespace capture=voxgleam::recording::windows_input_handoff;
namespace consent=voxgleam::recording::windows_mic_consent;
using Id=consent::Id;

struct Folder {
    Id view{},chooser{},epoch{},approval{};
    std::uint64_t volume{};
    std::array<std::uint8_t,16> file{};
    std::wstring leaf; // one approved leaf, never a path or a fallback folder
    friend bool operator==(const Folder&,const Folder&)=default;
};
struct Review {
    consent::Context app; // exact verified process/logon/window/permission policy and selected input
    capture::raw::Choice input;
    capture::FormatReview format;
    Folder folder;
};

enum class PermissionProof { unavailable, diagnosticOnly, freshAwaitedSameApp };
enum class Submit { refusedBeforeAdmission, accepted, uncertain };
enum class Outcome {
    unobserved, stoppedBeforeRename, confirmedNoRename, renameAdmittedUnknown, verifiedExactPair
};
enum class State { off, awaitingReview, ready, checking, running, retiring, noPublication, published, unknown };
enum class Block { none, permission, input, folder, notSubmitted, retired };

// An exact, one-use command allocated only at the visible Record gesture.
// Presenters accept only the same object back, not a reconstructed counter.
struct Command {
    std::shared_ptr<const Review> reviewed;
    Id sequence{};
};
using Ticket=std::shared_ptr<const Command>;
struct Fresh {
    Ticket ticket;
    consent::Context app;
    consent::Access access{consent::Access::unknown};
    PermissionProof permission{PermissionProof::unavailable};
    capture::raw::Choice input;
    capture::ReviewFormat format;
    Folder folder;
    bool exactEndpoint{},exactPinnedFolder{};
};
struct Completion {
    Ticket ticket;
    Outcome outcome{Outcome::unobserved};
    bool terminal{}; // worker has positively settled/released this exact attempt
    std::uint64_t frames{};
};

// No production implementation, no native code and no microphone request
// here. Fixtures inject synthetic authorities. A future real Workbench
// service must read its retained Windows capability/endpoint/folder from
// independent owner proofs, not echo the ticket or use diagnostic labels.
class Port {
public:
    virtual ~Port()=default;
    virtual Fresh observe(const Ticket&) noexcept=0; // nonprompting check scoped to this attempt
    // Only refusedBeforeAdmission attests that nothing was admitted. The
    // worker must enforce the same still-current evidence at its boundary.
    virtual Submit submit(const Ticket&) noexcept=0;
    virtual void revoke(const Ticket&) noexcept=0; // direct exact-owner veto, never fallback
};

// Presenter-only candidate. Serialize calls on the Workbench UI owner;
// backend completion returns to that owner after submit() unwinds. Live
// transport policy changes must revoke the exact accepted command. Unknown
// publication pins its original receipt and disables all new Start actions.
class Presenter final {
public:
    explicit Presenter(Port& service,bool enableFixture=false) noexcept
        :port_(service),state_(enableFixture?State::awaitingReview:State::off){}
    Presenter(const Presenter&)=delete;
    Presenter& operator=(const Presenter&)=delete;
    ~Presenter(){retire();}

    // The actual owner offers newly reviewed scopes; view epochs are
    // strictly increasing, including selecting A -> B -> A and leaving.
    [[nodiscard]] std::shared_ptr<const Review> offer(const Review& newlyReviewed) noexcept try {
        if(state_==State::off || job_ || !valid(newlyReviewed) || newlyReviewed.app.view<=highWater_) return {};
        auto frozen=std::make_shared<const Review>(newlyReviewed);
        offered_=frozen;
        displayReview_=frozen; // Stable through terminal result; changes only with a fresh review.
        highWater_=newlyReviewed.app.view;
        state_=State::ready;block_=Block::none;
        return frozen;
    } catch(...) {return {};}

    [[nodiscard]] bool start(const std::shared_ptr<const Review>& displayed,bool directUserRelease) noexcept {
        if(!directUserRelease || state_!=State::ready || !displayed || displayed!=offered_ || job_ ||
           sequence_==(std::numeric_limits<Id>::max)()) return false;
        auto snapshot=std::exchange(offered_,{});
        try {job_=std::make_shared<const Command>(Command{snapshot,++sequence_});}
        catch(...) {finishNoPublication(Block::notSubmitted);return false;}
        const auto exact=job_;
        state_=State::checking;
        const auto fresh=port_.observe(exact);
        // A view/policy-loss event can reenter during verification.
        if(state_==State::retiring) {finishNoPublication(Block::retired);return false;}
        if(const auto rejected=blocking(*exact,fresh);rejected!=Block::none) {
            finishNoPublication(rejected);return false;
        }
        state_=State::running; // publish before the submit port may reenter retirement
        submitted_=true;
        submitting_=true;
        const auto admission=port_.submit(exact);
        submitting_=false;
        if(admission==Submit::refusedBeforeAdmission) {
            finishNoPublication(state_==State::retiring?Block::retired:Block::notSubmitted);
            return false;
        }
        if(admission==Submit::uncertain) {
            state_=State::unknown; // no retry even if the writer/connection did not acknowledge
            return false;
        }
        return state_==State::running; // a reentrant revoke still leaves a receipt to settle
    }

    void retire() noexcept {
        offered_.reset();
        if(!job_) {
            if(state_==State::ready) state_=State::awaitingReview;
            return;
        }
        if(state_!=State::unknown) state_=State::retiring;
        if(submitted_ && !revokeSent_) {
            revokeSent_=true;
            const auto exact=job_; // retain the old attempt across a reentrant completion
            port_.revoke(exact);
        }
    }

    [[nodiscard]] bool settle(const Completion& receipt) noexcept {
        if(submitting_ || !job_ || receipt.ticket!=job_ || (state_!=State::running && state_!=State::retiring &&
                                            state_!=State::unknown)) return false;
        // Only evidence for this exact live command can latch. A claim of
        // admitted rename is irreversible at this presentation boundary,
        // even if the worker hasn't yet settled or verified its readback.
        if(receipt.outcome==Outcome::renameAdmittedUnknown || receipt.outcome==Outcome::verifiedExactPair)
            admitted_=true;
        if(receipt.terminal && receipt.outcome==Outcome::verifiedExactPair && receipt.frames) {
            releaseJob();block_=Block::none;state_=State::published;return true;
        }
        if(receipt.terminal && !receipt.frames &&
           (receipt.outcome==Outcome::stoppedBeforeRename || receipt.outcome==Outcome::confirmedNoRename)) {
            if(admitted_) return false; // contradictory: leave this exact attempt locked until positive readback
            finishNoPublication(state_==State::retiring?Block::retired:Block::none);return true;
        }
        // Generic uncertainty (e.g. lost submission acknowledgment) isn't
        // evidence that rename was admitted. It still locks new attempts,
        // but may accept a later exact, affirmative pre-rename result.
        state_=State::unknown;block_=Block::none;return true;
    }

    [[nodiscard]] bool displays(const std::shared_ptr<const Review>& exact) const noexcept {
        return exact && displayReview_==exact;
    }
    [[nodiscard]] State state() const noexcept {return state_;}
    [[nodiscard]] Block block() const noexcept {return block_;}
    [[nodiscard]] bool mayStart() const noexcept {return state_==State::ready && bool(offered_) && !job_;}
    [[nodiscard]] std::string_view copy() const noexcept {
        switch(state_) {
            case State::off: return "Windows 双轨录音试验未启用。";
            case State::awaitingReview: return "请确认本次录音的麦克风、通道和保存目录。";
            case State::ready: return "已选择输入和目录。点击开始时将重新核对。";
            case State::checking: return "正在重新核对本应用的麦克风权限、所选输入和目录。";
            case State::running: return "本次录音尚未确认保存。";
            case State::retiring: return "正在结束本次操作，等待保存结果。";
            case State::published: return "已保存并核对干声 raw.wav 与湿声 wet.wav。";
            case State::unknown: return "无法确认这次是否已保存。请只读核对原选目录中的本次录音，不要重复保存。";
            case State::noPublication:
                switch(block_) {
                    case Block::permission: return "未确认本应用的麦克风权限；本次未保存。";
                    case Block::input: return "无法确认所选输入和通道；本次未保存。";
                    case Block::folder: return "无法确认所选保存目录；本次未保存。";
                    default: return "已确认本次没有保存录音。";
                }
        }
        return {};
    }
private:
    [[nodiscard]] static bool valid(const Review& r) noexcept {
        const auto& folder=r.folder;
        const auto& input=r.input;
        return r.app.complete() && input.input && input.catalog==r.app.catalog &&
            input.incarnation==r.app.incarnation && r.format.view==r.app.view && r.format.gesture &&
            r.format.format.valid() && input.rate==r.format.format.rate && input.channels==r.format.format.channels &&
            input.monoChannel<input.channels && folder.view==r.app.view && folder.chooser && folder.epoch &&
            folder.approval && folder.approval!=r.format.gesture && folder.volume &&
            std::ranges::any_of(folder.file,[](auto b){return b!=0;}) &&
            !folder.leaf.empty() && folder.leaf.size()<=64 && folder.leaf.front()!=L'.' &&
            folder.leaf.front()!=L' ' && folder.leaf.back()!=L'.' && folder.leaf.back()!=L' ' &&
            std::ranges::none_of(folder.leaf,[](wchar_t ch){return ch<32 ||
                std::wstring_view(L"<>:\"/\\|?*").find(ch)!=std::wstring_view::npos;});
    }
    [[nodiscard]] static Block blocking(const Command& exact,const Fresh& fresh) noexcept {
        const auto& r=*exact.reviewed;
        if(!fresh.ticket || fresh.ticket.get()!=&exact || fresh.app!=r.app ||
           fresh.access!=consent::Access::allowed || fresh.permission!=PermissionProof::freshAwaitedSameApp)
            return Block::permission;
        if(!fresh.exactEndpoint || fresh.input!=r.input || fresh.format!=r.format.format) return Block::input;
        if(!fresh.exactPinnedFolder || fresh.folder!=r.folder) return Block::folder;
        return Block::none;
    }
    void releaseJob() noexcept {job_.reset();revokeSent_=false;submitted_=false;admitted_=false;}
    void finishNoPublication(Block cause) noexcept {
        releaseJob(); block_=cause;state_=State::noPublication;
    }
    Port& port_;
    State state_;
    Block block_{Block::none};
    Id highWater_{},sequence_{};
    std::shared_ptr<const Review> offered_,displayReview_;
    Ticket job_;
    bool revokeSent_{},submitted_{},submitting_{},admitted_{};
};
} // namespace desktop::win_reviewed_pair_presenter
