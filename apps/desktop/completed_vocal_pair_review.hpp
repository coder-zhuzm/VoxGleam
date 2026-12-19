#pragma once
#include "apps/desktop/completed_vocal_pair.hpp"
#include <cstdint>
#include <limits>
#include <optional>

namespace voxgleam::desktop::completed_vocal::review {
using Id=std::uint64_t;

enum class Source { none, pending, offered, loading, verified, unavailable, stale };
enum class Route { notAttached, unselected, offered, stale, notStereo, unavailable };
enum class Motion { idle, opening, playing, paused, stopping, quarantined };
enum class Action { none, load, raw, wet, seek, chooseOutput, play, pause, stop };
enum class SourceNote { notVisible, noTake, saving, overLimit, loadOffered, loading, verified, unavailable, stale };
enum class OutputNote {
    loadFirst, notAttached, occupied, chooseOutput, invalidSelection, stereoRequired,
    rateMismatch, unavailable, playOffered, opening, playing, paused, releaseRequired, stopping, quarantined
};

// Compact strings for the review strip. Calling an action never changes
// what these say; only the corresponding host observation may do so.
[[nodiscard]] inline constexpr const char* label(SourceNote n) noexcept {
    switch(n) {
        case SourceNote::notVisible: return "";
        case SourceNote::noTake: return "录音完成后可载入回听";
        case SourceNote::saving: return "正在保存双轨";
        case SourceNote::overLimit: return "超过 3 分钟，无法在应用内回听。双轨文件已保留。";
        case SourceNote::loadOffered: return "双轨已保存";
        case SourceNote::loading: return "正在校验干声与湿声";
        case SourceNote::verified: return "双轨已校验";
        case SourceNote::unavailable: return "缺少有效双轨回听凭据";
        case SourceNote::stale: return "此次回听已失效";
    }
    return "";
}
[[nodiscard]] inline constexpr const char* label(OutputNote n) noexcept {
    switch(n) {
        case OutputNote::loadFirst: return "";
        case OutputNote::notAttached: return "当前版本未接入双轨播放";
        case OutputNote::occupied: return "录音或其他播放尚未释放";
        case OutputNote::chooseOutput: return "选择输出设备";
        case OutputNote::invalidSelection: return "上一次选择已失效，请重新选择输出";
        case OutputNote::stereoRequired: return "需要双声道输出";
        case OutputNote::rateMismatch: return "输出采样率与录音不一致";
        case OutputNote::unavailable: return "当前不能播放，请重选输出";
        case OutputNote::playOffered: return "点击播放后核验并打开所选输出";
        case OutputNote::opening: return "正在核验输出";
        case OutputNote::playing: return "播放中";
        case OutputNote::paused: return "已暂停";
        case OutputNote::releaseRequired: return "须先释放上一次输出";
        case OutputNote::stopping: return "正在关闭输出";
        case OutputNote::quarantined: return "未确认输出关闭，暂不可录音或切换";
    }
    return "";
}

struct Endpoint {
    Id catalog{},object{};
    unsigned rate{},channels{}; // exact offered output mapping, not a name or default device
    friend bool operator==(const Endpoint&,const Endpoint&)=default;
    [[nodiscard]] bool valid() const noexcept {return catalog && object;}
};
struct Playback {
    Motion state{};
    Ticket take;
    Endpoint output;
    Id lease{}; // positive, local and not reused, including across stop/reopen
    bool pauseSupported{},liveSeekSupported{};
    friend bool operator==(const Playback&,const Playback&)=default;
};

// Trusted message-thread snapshot from the mounted host. Scope is the exact
// saved writer receipt, not the path shown in the recording panel. Known
// rate/frames are optional BEFORE load but must come from the receipt, even
// if no read capability can be issued (e.g. an overlong take). Never infer a
// duration or a verified pair from a successful save, WAV name or stale reply.
struct Facts {
    bool visible{};
    Ticket take;
    Source evidence{};
    unsigned rate{};
    std::uint64_t frames{};
    Route route{};
    Endpoint explicitOutput;
    bool mayAcquireOutput{}; // positive preflight from shared Workbench authority; not a lease
    Playback playback;     // actual backend acknowledgement, not a pending UI command
    Lane lane{Lane::rawInput};
    // Callback-owned clock while active. After positive drain the host may
    // retain its last rendered frame; no token or Play intent is retained.
    std::uint64_t frame{};
    friend bool operator==(const Facts&,const Facts&)=default;
};
struct Controls {
    SourceNote source{SourceNote::notVisible};
    OutputNote output{OutputNote::loadFirst};
    std::uint64_t frames{},frame{};
    unsigned rate{};
    Lane lane{Lane::rawInput};
    bool load{},raw{},wet{},seek{},chooseOutput{},play{},pause{},stop{};
};
struct Intent {
    Action action{};
    Ticket take;
    Endpoint output{};
    Id playbackLease{};
    Lane lane{Lane::rawInput};
    // A lane switch, Pause, Stop or Resume never seeks to the last UI poll.
    // Only an explicit Seek or a new stopped->Play carries a start frame.
    std::optional<std::uint64_t> frame{};
};

// Explicit opt-in, one instance per unique mounted owner. This is an inert
// presenter: no executor, files, audio transport or automatic dispatch. State
// updates reflect observations only. Press pins the old offering; release
// returns at most one command to revalidate in the real, exclusive owner.
class Controller final {
public:
    explicit Controller(Id owner) noexcept:owner_(owner) {}
    Controller(const Controller&)=delete;
    Controller& operator=(const Controller&)=delete;
    class Gesture final {
    public:
        Gesture(const Gesture&)=default;
        Gesture& operator=(const Gesture&)=default;
    private:
        friend class Controller;
        Gesture(Id owner,Id revision,Action action,std::uint64_t target) noexcept
            :owner_(owner),revision_(revision),action_(action),target_(target) {}
        Id owner_,revision_;
        Action action_;
        std::uint64_t target_;
    };
    [[nodiscard]] Controls present(const Facts& current) noexcept {
        observe(current);
        return controls();
    }
    [[nodiscard]] std::optional<Gesture> press(Action action,const Facts& fresh,
                                                std::uint64_t seekTarget=0) noexcept {
        observe(fresh);
        if (!allows(action,seekTarget)) return {};
        return Gesture(owner_,revision_,action,seekTarget);
    }
    [[nodiscard]] std::optional<Intent> release(const Gesture& gesture,const Facts& fresh,
                                                  bool explicitGesture,std::optional<std::uint64_t> finalSeek={}) noexcept {
        observe(fresh);
        const auto target=gesture.action_==Action::seek?finalSeek.value_or(gesture.target_):gesture.target_;
        if (!explicitGesture || (finalSeek && gesture.action_!=Action::seek) || gesture.owner_!=owner_ ||
            gesture.revision_!=revision_ || !allows(gesture.action_,target) || !advance()) return {};
        const auto action=gesture.action_;
        const auto& s=facts_;
        // Stop retires the exact owned output, even if its source has since
        // gone stale. It must never target a new selection or prove a drain.
        if (action==Action::stop)
            return Intent{action,s.playback.take,s.playback.output,s.playback.lease};
        const bool playingOrPaused=s.playback.state==Motion::playing || s.playback.state==Motion::paused;
        if (action==Action::load || action==Action::chooseOutput) return Intent{action,s.take};
        Intent result{action,s.take};
        if (action==Action::play || playingOrPaused) result.output=s.explicitOutput;
        if (playingOrPaused) result.playbackLease=s.playback.lease;
        result.lane=action==Action::raw?Lane::rawInput:action==Action::wet?Lane::printedVocal:s.lane;
        if (action==Action::seek) result.frame=target;
        if (action==Action::play && !playingOrPaused) result.frame=s.frame==s.frames?0:s.frame;
        return result;
    }
private:
    static bool knownRate(unsigned rate) noexcept {return rate==44100 || rate==48000;}
    [[nodiscard]] bool advance() noexcept {
        if (revision_==std::numeric_limits<Id>::max()) {exhausted_=true;return false;}
        ++revision_;
        return true;
    }
    void observe(const Facts& fresh) noexcept {
        auto controls=fresh;
        // Cursor ticks alone do not change a Play/Pause gesture's authority.
        // Still reject an out-of-bounds cursor, including on release.
        controls.frame=facts_.frame;
        if (facts_!=controls) (void)advance();
        facts_=fresh;
    }
    [[nodiscard]] bool exactOwner() const noexcept {
        return owner_ && facts_.take.valid() && facts_.take.owner==owner_;
    }
    [[nodiscard]] bool ownedPlayback() const noexcept {
        const auto& p=facts_.playback;
        return p.lease && p.take.valid() && p.take.owner==owner_ && p.output.valid();
    }
    [[nodiscard]] bool samePlayback() const noexcept {
        return ownedPlayback() && facts_.playback.take==facts_.take && facts_.playback.output==facts_.explicitOutput;
    }
    [[nodiscard]] SourceNote sourceNote() const noexcept {
        const auto& s=facts_;
        if (s.evidence==Source::none) return SourceNote::noTake;
        if (s.evidence==Source::pending) return SourceNote::saving;
        if (s.evidence==Source::stale || !exactOwner()) return SourceNote::stale;
        if (knownRate(s.rate) && s.frames>std::uint64_t(s.rate)*app::maxSelectionSeconds) return SourceNote::overLimit;
        const bool knownTimeline=s.frames && knownRate(s.rate);
        switch(s.evidence) {
            case Source::offered: return knownTimeline?SourceNote::loadOffered:SourceNote::unavailable;
            case Source::loading: return SourceNote::loading;
            case Source::verified: return knownTimeline?SourceNote::verified:SourceNote::unavailable;
            default: return SourceNote::unavailable;
        }
    }
    [[nodiscard]] OutputNote outputNote(SourceNote source) const noexcept {
        const auto& s=facts_;
        if (s.playback.state==Motion::quarantined) return OutputNote::quarantined;
        if (s.playback.state==Motion::stopping) return OutputNote::stopping;
        if (s.playback.state==Motion::idle && s.playback.lease) return OutputNote::releaseRequired;
        if (s.playback.state!=Motion::idle && (!samePlayback() || source!=SourceNote::verified))
            return OutputNote::releaseRequired;
        if (source!=SourceNote::verified) return OutputNote::loadFirst;
        switch(s.route) {
            case Route::notAttached: return OutputNote::notAttached;
            case Route::stale: return OutputNote::invalidSelection;
            case Route::notStereo: return OutputNote::stereoRequired;
            case Route::unavailable: return OutputNote::unavailable;
            case Route::unselected: return s.mayAcquireOutput?OutputNote::chooseOutput:OutputNote::occupied;
            case Route::offered: break;
        }
        if (!s.explicitOutput.valid()) return OutputNote::invalidSelection;
        if (s.explicitOutput.channels!=2) return OutputNote::stereoRequired;
        if (s.explicitOutput.rate!=s.rate) return OutputNote::rateMismatch;
        if (s.frame>s.frames || (s.lane!=Lane::rawInput && s.lane!=Lane::printedVocal))
            return OutputNote::unavailable;
        switch(s.playback.state) {
            case Motion::opening: return OutputNote::opening;
            case Motion::playing: return OutputNote::playing;
            case Motion::paused: return s.playback.pauseSupported?OutputNote::paused:OutputNote::releaseRequired;
            default: return s.mayAcquireOutput?OutputNote::playOffered:OutputNote::occupied;
        }
    }
    [[nodiscard]] Controls controls() const noexcept {
        const auto& s=facts_;
        Controls c;
        if (!s.visible || !owner_ || exhausted_) return c;
        c.source=sourceNote();
        c.output=outputNote(c.source);
        c.stop=ownedPlayback() && (s.playback.state==Motion::playing || s.playback.state==Motion::paused ||
                                  s.playback.state==Motion::opening || s.playback.state==Motion::quarantined);
        const bool idle=s.playback.state==Motion::idle && !s.playback.lease;
        c.load=c.source==SourceNote::loadOffered && idle;
        if (c.source!=SourceNote::verified || s.frame>s.frames ||
            (s.lane!=Lane::rawInput && s.lane!=Lane::printedVocal)) return c;
        c.frames=s.frames; c.rate=s.rate; c.frame=s.frame; c.lane=s.lane;
        const bool editable=idle || c.output==OutputNote::playing || c.output==OutputNote::paused;
        c.raw=c.wet=editable;
        c.seek=idle || (editable && s.playback.liveSeekSupported);
        c.chooseOutput=idle && s.route!=Route::notAttached && s.mayAcquireOutput;
        c.play=c.output==OutputNote::playOffered || c.output==OutputNote::paused;
        c.pause=c.output==OutputNote::playing && s.playback.pauseSupported;
        return c;
    }
    [[nodiscard]] bool allows(Action action,std::uint64_t frame) const noexcept {
        const auto c=controls();
        switch(action) {
            case Action::load: return c.load;
            case Action::raw: return c.raw;
            case Action::wet: return c.wet;
            case Action::seek: return c.seek && frame<=c.frames;
            case Action::chooseOutput: return c.chooseOutput;
            case Action::play: return c.play;
            case Action::pause: return c.pause;
            case Action::stop: return c.stop;
            default: return false;
        }
    }
    Id owner_,revision_{1};
    Facts facts_;
    bool exhausted_{};
};
}
