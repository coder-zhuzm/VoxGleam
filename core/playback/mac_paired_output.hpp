#pragma once

#include "apps/desktop/completed_vocal_pair.hpp"
#include "core/playback/mac_output_slot.hpp"
#include "core/playback/sealed_pair_render.hpp"
#include "core/rack/mac_endpoint_registry.hpp"
#if defined(__APPLE__) && (!defined(VOXGLEAM_ENABLE_MAC_LIVE_RACK) || !VOXGLEAM_ENABLE_MAC_LIVE_RACK)
#include "core/playback/mac_auhal_output.hpp"
#endif
#include <array>
#include <atomic>
#include <memory>

namespace voxgleam::playback::mac_pair_output {
namespace readback=voxgleam::desktop::completed_vocal;
using readback::Lane;
using readback::Pair;
using readback::Ticket;
using rack::mac_endpoints::Endpoint;
using rack::mac_endpoints::Side;
using rack::mac_endpoints::Snapshot;
using rack::mac_endpoints::Transport;

struct Selection {
    std::uint64_t catalog{};
    std::uint32_t object{};
    friend bool operator==(const Selection&,const Selection&)=default;
};
struct Row {
    Selection id;
    std::string name; // display only; never a route identity
    unsigned rate{};
};

// Only the real Workbench's same transport authority may issue this grant,
// after all Analysis, capture, monitoring and streaming native routes have
// been positively retired. Keep the authority reserved for us through native
// close AND callback drain even if current() is revoked. Never mint this from
// an idle meter, a UI bool, an output pick or a successful recording receipt.
class ExclusiveLease {
public:
    virtual ~ExclusiveLease()=default;
    [[nodiscard]] virtual bool current(const Ticket&,Selection) const noexcept=0;
};

namespace detail {
[[nodiscard]] inline bool validLane(Lane lane) noexcept {
    return lane==Lane::rawInput || lane==Lane::printedVocal;
}
inline constexpr unsigned maxFrames=32768;
}

template<class Driver> class OutputOwner;

// Only one serialized native output owner. The device callback gets a
// generation, never a pointer or a pathname. A stale generation cannot revoke
// the current route. The shared Analysis slot is held until exact native drain.
class CallbackLease final {
public:
    using Token=std::uintptr_t;
    [[nodiscard]] static bool supported(const Endpoint& e) noexcept {
        return e.object && !e.uid.empty() && !e.name.empty() &&
                e.output.channels==2 && (e.rate==44100 || e.rate==48000) &&
                (e.transport==Transport::builtIn || e.transport==Transport::usb || e.transport==Transport::bluetooth);
    }
private:
    template<class Driver> friend class OutputOwner;
    CallbackLease()=default;
    CallbackLease(const CallbackLease&)=delete;
    CallbackLease& operator=(const CallbackLease&)=delete;
    // Its containing owner must remain alive, even when closing is uncertain.
    ~CallbackLease()=default;

    // Serialized control owner. Starts silent even after initial callbacks.
    [[nodiscard]] Token prepare(const Endpoint& e,const Snapshot& latest,const Ticket& ticket,
            std::shared_ptr<const Pair> owner,Lane lane,std::uint64_t relativeFrame) noexcept {
        const auto shape=owner?owner->timeline(ticket):std::nullopt;
        if (key_ || !supported(e) || !latest.retain(Side::output,&e) || !shape ||
            e.rate!=shape->rate || !detail::validLane(lane) || relativeFrame>=shape->frames ||
            !mac_output::ProcessOutputSlot::claim()) return 0;
        if (next_==std::numeric_limits<Token>::max()) {
            mac_output::ProcessOutputSlot::release();
            return 0;
        }
        pair_=std::move(owner);
        ticket_=ticket;
        rate_=e.rate;
        cursor_.nextFrame=relativeFrame;
        position_.store(relativeFrame);
        lane_.store(lane);
        playing_.store(false);
        key_=++next_; // shared slot serializes all lease creation
        current_.store(this);
        active_.store(key_);
        return key_;
    }
    [[nodiscard]] bool beginPlay() noexcept {
        if (!open() || lost()) return false;
        playing_.store(true);
        return !lost();
    }
    [[nodiscard]] bool chooseLane(Lane lane) noexcept {
        if (!open() || lost() || !detail::validLane(lane)) return false;
        lane_.store(lane);
        return !lost();
    }
    [[nodiscard]] bool open() const noexcept { return key_!=0; }
    [[nodiscard]] bool lost() const noexcept { return open() && active_.load()!=key_; }
    [[nodiscard]] bool playing() const noexcept { return open() && !lost() && playing_.load(); }
    [[nodiscard]] std::uint64_t position() const noexcept { return position_.load(); }

    void stop() noexcept { revoke(key_); playing_.store(false); }

    // Only after the exact AUHAL/native unit was stopped, unregistered and
    // disposed. Reject any callback that had already entered and retained
    // the context. No promise about the physical DAC's queued samples.
    [[nodiscard]] bool retire() noexcept {
        if (!key_) return true;
        stop();
        if (rendering_.test()) return false;
        current_.store(nullptr);
        pair_.reset();
        key_=0;
        mac_output::ProcessOutputSlot::release();
        return true;
    }
public:
    static void revoke(Token key) noexcept {
        if (key) active_.compare_exchange_strong(key,0);
    }
    static bool render(Token key,float* const* out,unsigned channels,unsigned frames) noexcept {
        return renderDevice(key,out,channels,frames)==mac_output::SubmitBlock::audio;
    }
    static mac_output::SubmitBlock renderDevice(Token key,float* const* out,
                                                 unsigned channels,unsigned frames) noexcept {
        using enum mac_output::SubmitBlock;
        if (!out || channels!=2 || !frames || frames>detail::maxFrames || !out[0] || !out[1]) {
            revoke(key);
            return drop; // no reliable output shape to clear
        }
        // Do not touch stale or competing buffers: those pointers may also
        // be held by a current native callback. AUHAL must drop, not submit.
        if (!key || active_.load()!=key) return drop;
        if (rendering_.test_and_set()) { revoke(key); return drop; }
        struct Unpin { ~Unpin(){ rendering_.clear(); } } unpin;
        const auto clearOwned=[&]() noexcept {
            std::fill_n(out[0],frames,0.f);
            std::fill_n(out[1],frames,0.f);
            return drop;
        };
        if (active_.load()!=key) return clearOwned();
        auto* owner=current_.load();
        if (!owner || !owner->pair_) { revoke(key); return clearOwned(); }
        auto next=owner->cursor_; // do not commit a failed or invalidated block
        const auto block=renderSealedPair(*owner->pair_,owner->ticket_,owner->lane_.load(),
                      {owner->playing_.load(),std::nullopt},owner->rate_,next,
                      {out[0],frames},{out[1],frames});
        if (active_.load()!=key) return clearOwned();
        if (!block.canSubmit() ||
            (block.status!=PairBlockStatus::rendered && block.status!=PairBlockStatus::endOfTake &&
             block.status!=PairBlockStatus::paused)) {
            revoke(key);
            return clearOwned();
        }
        owner->cursor_=next;
        owner->position_.store(next.nextFrame);
        if (block.status==PairBlockStatus::endOfTake) owner->playing_.store(false);
        return block.renderedFrames?audio:silence;
    }

private:
    static_assert(std::atomic<CallbackLease*>::is_always_lock_free);
    static_assert(std::atomic<Token>::is_always_lock_free);
    static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
    static_assert(std::atomic<Lane>::is_always_lock_free && std::atomic_bool::is_always_lock_free);
    inline static std::atomic<CallbackLease*> current_{};
    inline static std::atomic<Token> active_{};
    inline static std::atomic_flag rendering_{};
    inline static Token next_{};
    Token key_{}; // control only
    std::shared_ptr<const Pair> pair_;
    Ticket ticket_;
    unsigned rate_{};
    PairCursor cursor_;
    std::atomic_bool playing_{};
    std::atomic<Lane> lane_{Lane::rawInput};
    std::atomic<std::uint64_t> position_{};
};

enum class PlayResult { playing, unavailable, occupied, changed, quarantined };

// Top-level serialized control owner (never audio thread). Driver is the
// existing AUHAL output-only implementation in production, or a fake port
// in tests. Not mounted in any workspace without the real host authority.
template<class Driver>
class OutputOwner final {
    struct Pick { Selection id; Endpoint device; };
    struct State {
        CallbackLease callback;
        Driver driver;
        std::shared_ptr<const ExclusiveLease> held;
        Snapshot catalog;
        std::uint64_t revision{};
        std::optional<Pick> chosen;
        Selection bound;
        Ticket ticket;
    };
public:
    OutputOwner(): state_(std::make_unique<State>()) {}
    OutputOwner(const OutputOwner&)=delete;
    OutputOwner& operator=(const OutputOwner&)=delete;
    ~OutputOwner() {
        // Native shutdown uncertainty cannot free immutable samples, cookie
        // ownership or the real transport grant from underneath late calls.
        if (!stop()) (void)state_.release();
    }
    [[nodiscard]] std::vector<Row> refresh(bool explicitlyPressed) try {
        auto& s=*state_;
        if (!explicitlyPressed || s.callback.open()) return {};
        s.chosen.reset();
        s.revision=nextRevision();
        s.catalog={};
        if (!s.revision) return {};
        s.catalog=s.driver.snapshot();
        std::vector<Row> rows;
        for (const auto& e:s.catalog.rows) {
            if (CallbackLease::supported(e) && s.catalog.lookup(Side::output,e.object)==&e)
                rows.push_back({{s.revision,e.object},e.name,e.rate});
        }
        return rows;
    } catch(...) {
        state_->catalog={};
        return {};
    }
    [[nodiscard]] bool choose(Selection pressed,bool explicitlyPressed) noexcept try {
        auto& s=*state_;
        if (!explicitlyPressed || s.callback.open() || !pressed.catalog || pressed.catalog!=s.revision) return false;
        const auto* row=s.catalog.lookup(Side::output,pressed.object);
        s.chosen.reset(); // current explicit failure has no fallback
        if (!row || !CallbackLease::supported(*row)) return false;
        s.chosen=Pick{pressed,*row}; // no opening or change to system defaults
        return true;
    } catch(...) {
        return false;
    }

    [[nodiscard]] PlayResult play(Selection seen,const Ticket& ticket,std::shared_ptr<const Pair> pair,
                Lane lane,std::uint64_t relativeFrame,std::shared_ptr<const ExclusiveLease> authority,
                bool explicitlyPressed) noexcept {
        auto& s=*state_;
        if (!explicitlyPressed || !authority || !authority->current(ticket,seen) ||
            !pair || !detail::validLane(lane) || !s.chosen || s.chosen->id!=seen)
            return PlayResult::unavailable;
        if (s.callback.open()) return PlayResult::occupied;
        const auto timeline=pair->timeline(ticket);
        if (!timeline || timeline->rate!=s.chosen->device.rate || relativeFrame>=timeline->frames)
            return PlayResult::unavailable;
        const auto fresh=s.driver.snapshot();
        if (!fresh.retain(Side::output,&s.chosen->device)) {
            s.chosen.reset();
            return PlayResult::changed;
        }
        const auto key=s.callback.prepare(s.chosen->device,fresh,ticket,std::move(pair),lane,relativeFrame);
        if (!key) return PlayResult::occupied;
        s.held=std::move(authority);
        s.bound=seen;
        s.ticket=ticket;
        if (!s.held->current(ticket,seen) ||
            !s.driver.start(s.chosen->device,timeline->rate,key) ||
            !s.driver.running() || !s.held->current(ticket,seen) || !s.callback.beginPlay()) {
            s.chosen.reset(); // no fallback or automatic reopen after a start fault
            return stop()?PlayResult::changed:PlayResult::quarantined;
        }
        return PlayResult::playing;
    }
    [[nodiscard]] bool chooseLane(const Ticket& ticket,Lane lane,bool explicitlyPressed) noexcept {
        auto& s=*state_;
        return explicitlyPressed && s.held && s.ticket==ticket &&
               s.held->current(ticket,s.bound) && s.callback.chooseLane(lane);
    }
    // False means quarantined. True may mean still playing; only !open()
    // proves this owner released the native route and host grant.
    [[nodiscard]] bool service(const Ticket& current) noexcept {
        auto& s=*state_;
        if (!s.callback.open()) return true;
        if (!s.driver.running() || s.callback.lost() || current!=s.ticket ||
            !s.held || !s.held->current(current,s.bound)) {
            s.chosen.reset();
            return stop(); // never restart, pick another device, or play after close
        }
        return s.callback.playing() || stop(); // close at EOF, never loop
    }
    [[nodiscard]] bool stop() noexcept {
        auto& s=*state_;
        if (!s.callback.open()) return true;
        s.callback.stop(); // silence before native stop or any retirement attempt
        if (!s.driver.close() || !s.callback.retire()) {
            s.chosen.reset();
            return false;
        }
        s.bound={};
        s.ticket={};
        s.held.reset(); // only release actual authority on positive close and drain
        return true;
    }
    [[nodiscard]] bool open() const noexcept { return state_->callback.open(); }
    [[nodiscard]] bool playing() const noexcept { return state_->callback.playing(); }
    [[nodiscard]] std::uint64_t position() const noexcept { return state_->callback.position(); }

private:
    static std::uint64_t nextRevision() noexcept {
        auto old=catalogSerial_.load();
        while (old!=std::numeric_limits<std::uint64_t>::max())
            if (catalogSerial_.compare_exchange_weak(old,old+1)) return old+1;
        return 0;
    }
    inline static std::atomic<std::uint64_t> catalogSerial_{};
    std::unique_ptr<State> state_;
};

#if defined(__APPLE__) && (!defined(VOXGLEAM_ENABLE_MAC_LIVE_RACK) || !VOXGLEAM_ENABLE_MAC_LIVE_RACK)
class HalDriver final {
public:
    using Unit=mac_output::BasicUnit<CallbackLease>;
    [[nodiscard]] Snapshot snapshot() const noexcept { return rack::mac_endpoints::readSnapshot({}); }
    [[nodiscard]] bool start(const Endpoint& exact,unsigned rate,CallbackLease::Token key) noexcept {
        return unit_.start(exact,rate,key);
    }
    [[nodiscard]] bool running() const noexcept { return unit_.running(); }
    [[nodiscard]] bool close() noexcept { return unit_.close(); }
private:
    Unit unit_;
};
using NativeOutputOwner=OutputOwner<HalDriver>;
#endif

} // namespace voxgleam::playback::mac_pair_output
