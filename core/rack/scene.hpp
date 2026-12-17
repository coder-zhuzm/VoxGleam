#pragma once
#include "core/rack/callback.hpp"
#include "core/rack/four_band_eq.hpp"
#include "core/rack/send_draft.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Control-thread drafts only. Never scan, open a module, restore third-party
// state, publish to a running callback or re-arm a device from a scene.
namespace voxgleam::rack::scene {
using Bytes = std::vector<std::uint8_t>;
constexpr std::size_t slotCount = 4, maxSlotBytes = 1024 * 1024;
constexpr std::size_t maxUserScenes = 32, maxStateBytes = 8 * maxSlotBytes;
constexpr std::size_t maxNameBytes = 128;

struct PluginKey {
    // Canonical VST3 class UID + exact build fingerprint, never a display
    // name or a path from the scene. Neither is evidence of publisher trust.
    std::array<std::uint8_t,16> uid{};
    std::array<std::uint8_t,32> sha256{};
    bool operator==(const PluginKey&) const = default;
};
struct Candidate { PluginKey key; bool allowed{}; };
using Inventory = std::span<const Candidate>; // trusted, current scan; not persisted

struct Insert {
    PluginKey key;
    bool bypass{};
    Bytes state; // private opaque snapshot; never interpret as a command
    bool operator==(const Insert&) const = default;
};
struct Scene {
    Strip mic, backing;
    float mainGain{1};
    bool mainMute{};
    GateSettings gate;
    dsp::Params effects;
    std::array<dsp::Eq,2> extraEq{};
    SendSettings sendSettings;
    SendAmounts sends;
    std::array<std::optional<Insert>,slotCount> slots;

    // Move to a final index, shifting the intervening slots (including holes).
    bool move(std::size_t from, std::size_t to) {
        if (from>=slotCount || to>=slotCount) return false;
        if (from<to) std::rotate(slots.begin()+from,slots.begin()+from+1,slots.begin()+to+1);
        if (to<from) std::rotate(slots.begin()+to,slots.begin()+from,slots.begin()+from+1);
        return true;
    }
};
struct NamedScene { std::u8string name; Scene scene; };
struct Snapshot {
    Scene current;
    std::vector<NamedScene> users;
};

// Compare the typed working configuration and library a backup represents,
// not view selection, catalogue approval, transport or editor revisions.
[[nodiscard]] inline bool sameConfiguration(const Scene& a,const Scene& b) noexcept {
    const auto equalStrip=[](const Strip& x,const Strip& y) {
        return x.gain==y.gain && x.mute==y.mute && x.solo==y.solo;
    };
    return equalStrip(a.mic,b.mic) && equalStrip(a.backing,b.backing) &&
        a.mainGain==b.mainGain && a.mainMute==b.mainMute && a.gate==b.gate &&
        a.effects==b.effects && a.extraEq==b.extraEq && a.slots==b.slots &&
        SendDraft{a.sendSettings,a.sends}==SendDraft{b.sendSettings,b.sends};
}
[[nodiscard]] inline bool sameSnapshot(const Snapshot& a,const Snapshot& b) noexcept {
    if(!sameConfiguration(a.current,b.current) || a.users.size()!=b.users.size()) return false;
    for(std::size_t i=0;i<a.users.size();++i)
        if(a.users[i].name!=b.users[i].name || !sameConfiguration(a.users[i].scene,b.users[i].scene)) return false;
    return true;
}

// Starting points only, not measured recommendations. Factory entries are
// immutable and addressed independently of user labels.
inline std::array<NamedScene,4> factory() {
    Scene chat;
    chat.backing.mute=true;
    chat.gate.enabled=true;
    chat.effects.hpfHz=85;
    chat.effects.comp={-21,2.2,12,120};
    Scene pop;
    pop.backing.gain=.65f;
    pop.effects.hpfHz=65;
    pop.effects.comp={-19,1.8,20,110};
    pop.effects.deEss={6500,2};
    pop.sends={true,.10f,.18f};
    Scene solo;
    solo.backing.mute=true;
    solo.effects.hpfHz=55;
    solo.sends={true,0,.12f};
    Scene dry;
    dry.backing.mute=true;
    return {{{u8"\u76f4\u64ad\u804a\u5929",chat},{u8"\u6d41\u884c\u5531\u6b4c",pop},{u8"\u6e05\u5531",solo},{u8"\u7eaf\u5e72\u58f0",dry}}};
}

enum class Error { ok, locked, invalid, tooLarge, duplicateName, notFound,
                   missing, ambiguous, blocked, hostUnavailable, engineBusy };
struct Result {
    Error error{Error::ok};
    std::size_t slot{slotCount}; // zero-based, slotCount for non-slot errors
    explicit operator bool() const noexcept { return error==Error::ok; }
};

namespace detail {
// Strict UTF-8, no ASCII control characters / all-blank labels. Labels are
// compared byte-for-byte and never used as filesystem names.
inline bool validName(std::u8string_view value) {
    if (value.empty() || value.size()>maxNameBytes) return false;
    bool visible=false;
    for (std::size_t i=0;i<value.size();) {
        auto first=value[i++];
        if (first<32 || first==127) return false;
        if (first!=' ') visible=true;
        if (first<128) continue;
        if (first<0xc2 || first>0xf4) return false;
        const unsigned n=first<0xe0 ? 1 : first<0xf0 ? 2 : 3;
        if (n>value.size()-i) return false;
        auto second=value[i];
        if ((first==0xe0 && second<0xa0) || (first==0xed && second>=0xa0) ||
            (first==0xf0 && second<0x90) || (first==0xf4 && second>=0x90)) return false;
        for (unsigned j=0;j<n;++j)
            if ((value[i++]&0xc0)!=0x80) return false;
    }
    return visible;
}
inline Result validate(const Scene& s,std::size_t& budget) {
    const auto gain=[](float v,float hi) { return std::isfinite(v) && v>=0 && v<=hi; };
    Engine probe;
    if (!gain(s.mic.gain,2) || !gain(s.backing.gain,2) || !gain(s.mainGain,2) ||
        !SendDraft{s.sendSettings,s.sends}.valid() || !probe.configure(s.gate,s.effects,s.extraEq))
        return {Error::invalid};
    const auto blank=[](const auto& a) {
        return std::all_of(a.begin(),a.end(),[](auto byte) { return byte==0; });
    };
    for (std::size_t i=0;i<slotCount;++i) {
        const auto& p=s.slots[i];
        if (!p) continue;
        if (blank(p->key.uid) || blank(p->key.sha256)) return {Error::invalid,i};
        if (p->state.size()>maxSlotBytes || p->state.size()>budget) return {Error::tooLarge,i};
        budget-=p->state.size();
    }
    return {};
}
inline Result validateUsers(std::span<const NamedScene> users,std::size_t& budget) {
    if (users.size()>maxUserScenes) return {Error::tooLarge};
    for (std::size_t i=0;i<users.size();++i) {
        if (!validName(users[i].name)) return {Error::invalid};
        for (std::size_t j=0;j<i;++j)
            if (users[j].name==users[i].name) return {Error::duplicateName};
        if (auto r=validate(users[i].scene,budget); !r) return r;
    }
    return {};
}
} // namespace detail

inline Result validate(const Snapshot& s) {
    auto budget=maxStateBytes;
    if (auto r=detail::validate(s.current,budget); !r) return r;
    return detail::validateUsers(s.users,budget);
}

inline Error resolveKey(const PluginKey& key,Inventory inventory) noexcept {
    const Candidate* match=nullptr;
    for (const auto& c:inventory) {
        if (c.key!=key) continue;
        if (match) return Error::ambiguous;
        match=&c;
    }
    if (!match) return Error::missing;
    return match->allowed?Error::ok:Error::blocked;
}

// Check occupied slots, including bypassed ones. Missing, disabled or
// ambiguous entries never fall back to a same-name or different-build binary.
inline Result resolve(const Scene& s,Inventory inventory) {
    auto budget=maxStateBytes;
    if (auto r=detail::validate(s,budget); !r) return r;
    for (std::size_t i=0;i<slotCount;++i) {
        if (!s.slots[i]) continue;
        if (const auto error=resolveKey(s.slots[i]->key,inventory); error!=Error::ok) return {error,i};
    }
    return {};
}

// Serialize on one control owner. Activity comes from the recording/stream
// owners at commit time, never from a backup or an async file read. Unknown
// stays locked; one owner finishing must not release the other owner's lock.
enum class Activity { unknown, idle, busy };
class Editor final {
public:
    Editor()=default;
    Editor(const Editor&)=delete;
    Editor& operator=(const Editor&)=delete;
    void recording(Activity a) noexcept { recording_=a; }
    void streaming(Activity a) noexcept { streaming_=a; }
    bool locked() const noexcept {
        return recording_!=Activity::idle || streaming_!=Activity::idle;
    }
    const Snapshot& snapshot() const noexcept { return saved_; }

    // Stopped, narrow commit: only the four peak bands can change. No
    // plugin slot or external binary is affected, so no new scan is needed;
    // later explicit prepareBuiltins/recall still checks every occupied slot.
    [[nodiscard]] Result replacePeakEq(const four_eq::Bands& displayed,
                                       const four_eq::Bands& proposed) noexcept {
        if (locked()) return {Error::locked};
        auto& current=saved_.current;
        if (displayed!=four_eq::join(current.effects.eq,current.extraEq) || !four_eq::valid(proposed))
            return {Error::invalid};
        current.effects.eq={proposed[0],proposed[1]};
        current.extraEq={proposed[2],proposed[3]};
        return {};
    }
    // Stopped gate-only edit. Do not rewrite slots, mixer or the named bank.
    [[nodiscard]] Result replaceGate(const GateSettings& displayed,
                                     const GateSettings& proposed) noexcept {
        if (locked()) return {Error::locked};
        NoiseGate probe;
        if (displayed!=saved_.current.gate || !probe.configure(48000,proposed))
            return {Error::invalid};
        saved_.current.gate=proposed;
        return {};
    }
    // Stopped send-only edit. Never arm, instantiate plugs or rewrite other fields.
    [[nodiscard]] Result replaceSends(const SendDraft& displayed,const SendDraft& proposed) noexcept {
        if (locked()) return {Error::locked};
        auto& current=saved_.current;
        if (displayed!=SendDraft{current.sendSettings,current.sends} || !proposed.valid())
            return {Error::invalid};
        current.sendSettings=proposed.settings;
        current.sends=proposed.amounts;
        return {};
    }
    // Edit a copy of current, then commit once. All occupied slots are checked on
    // insertion, bypass, reordering and recall of factory/custom scenes.
    [[nodiscard]] Result replace(const Scene& draft,Inventory inventory={}) {
        if (locked()) return {Error::locked};
        if (auto r=resolve(draft,inventory); !r) return r;
        auto budget=maxStateBytes;
        if (auto r=detail::validateUsers(saved_.users,budget); !r) return r;
        if (auto r=detail::validate(draft,budget); !r) return r;
        Scene next=draft;
        saved_.current=std::move(next);
        return {};
    }
    // Narrow removal stays available after a catalog is revoked. Removing
    // one insert cannot grant authority to any of the remaining inserts.
    [[nodiscard]] Result removeSlot(std::size_t index) noexcept {
        if (locked()) return {Error::locked};
        if (index>=slotCount || !saved_.current.slots[index]) return {Error::notFound};
        saved_.current.slots[index].reset();
        return {};
    }
    [[nodiscard]] Result saveAs(std::u8string_view name) {
        return appendUser(name,saved_.current);
    }
    // A receipt only identifies this exact library. Even replacing a scene
    // with a namesake, or deleting then re-adding it, invalidates the view.
    [[nodiscard]] std::uint64_t libraryRevision() const noexcept { return libraryRevision_; }
    [[nodiscard]] Result saveRecoveredUser(std::size_t index,std::uint64_t revision,
            const std::array<Error,slotCount>& reviewed,Inventory inventory,std::u8string_view name) {
        if (locked()) return {Error::locked};
        if (revision!=libraryRevision_ || revision==std::numeric_limits<std::uint64_t>::max() ||
            index>=saved_.users.size()) return {Error::notFound};
        auto copy=saved_.users[index].scene;
        bool changed=false;
        for (std::size_t i=0;i<slotCount;++i) {
            auto& slot=copy.slots[i];
            const auto reason=slot?resolveKey(slot->key,inventory):Error::ok;
            if (reason!=reviewed[i]) return {Error::invalid,i};
            if (reason!=Error::ok) { slot.reset(); changed=true; }
        }
        if (!changed) return {Error::invalid};
        return appendUser(name,copy);
    }
    [[nodiscard]] Result erase(std::u8string_view name) {
        if (locked()) return {Error::locked};
        for (auto i=saved_.users.begin();i!=saved_.users.end();++i) {
            if (i->name==name) { saved_.users.erase(i); libraryChanged(); return {}; }
        }
        return {Error::notFound};
    }
    // Unselected entries are offline data: retain their blobs even if a
    // plug-in is missing. Re-check inventory on every explicit recall.
    [[nodiscard]] Result restore(const Snapshot& candidate,Inventory inventory={}) {
        if (locked()) return {Error::locked};
        if (auto r=validate(candidate); !r) return r;
        if (auto r=resolve(candidate.current,inventory); !r) return r;
        Snapshot next=candidate;
        saved_=std::move(next);
        libraryChanged();
        return {};
    }
    // Prepare a stopped D4 engine on its owner thread only. No arm bit or
    // device route lives in a scene. Storage must outlive Engine.
    [[nodiscard]] Result prepareBuiltins(Engine& engine,Sends& storage,CallbackControls& controls) const {
        if (locked()) return {Error::locked};
        const auto& s=saved_.current;
        for (std::size_t i=0;i<slotCount;++i)
            if (s.slots[i]) return {Error::hostUnavailable,i};
        if (engine.state()==RouteState::opening || engine.state()==RouteState::live)
            return {Error::engineBusy};
        if (!engine.configure(s.gate,s.effects,s.extraEq)) return {Error::invalid};
        if (!engine.useSends(&storage,s.sendSettings)) return {Error::engineBusy};
        controls={{false,s.mic,s.backing,s.mainGain,s.mainMute},s.sends};
        return {};
    }
private:
    [[nodiscard]] Result appendUser(std::u8string_view name,const Scene& copy) {
        if (locked()) return {Error::locked};
        if (!detail::validName(name)) return {Error::invalid};
        if (saved_.users.size()>=maxUserScenes) return {Error::tooLarge};
        for (const auto& u:saved_.users) if (u.name==name) return {Error::duplicateName};
        auto budget=maxStateBytes;
        if (auto r=detail::validateUsers(saved_.users,budget); !r) return r;
        const auto beforeCopy=budget;
        if (auto r=detail::validate(copy,budget); !r) return r;
        // Account for both keeping today's working draft and a later
        // explicit recall. Don't create a copy too large to recall.
        if (beforeCopy-budget>budget) return {Error::tooLarge};
        if (auto r=detail::validate(saved_.current,budget); !r) return r;
        saved_.users.push_back({std::u8string(name),copy});
        libraryChanged();
        return {};
    }
    void libraryChanged() noexcept {
        if (libraryRevision_!=std::numeric_limits<std::uint64_t>::max()) ++libraryRevision_;
    }
    std::uint64_t libraryRevision_{};
    Activity recording_{Activity::unknown},streaming_{Activity::unknown};
    Snapshot saved_;
};
}
