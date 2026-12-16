#pragma once
#include "core/rack/device_block.hpp"
#include "core/rack/stream_plan.hpp"
#include <atomic>
#include <limits>

namespace voxgleam::rack {

enum class Monitoring { unknown, hardwareDirect, reviewedSoftwareOnly };
struct StreamCheck {
    StreamFacts facts;
    Monitoring monitoring{Monitoring::unknown};
};
enum class StreamState : Id {
    idle, selected, opening, live,
    // All following states require a positive close receipt before reuse.
    stopping, disconnected, busy, changed, badBlock, badControls, controlOverflow
};
enum class CloseReceipt { unknown, failed, closedAndDrained };

// One serialized device owner; one render thread. Only state(), needsClose(),
// signalFault() and process() are callable off the owner thread. There is no
// OS ownership here: keep this object alive through close, including cancelled
// opens. On needsClose(), cancel/close that exact handle on the owner and
// join all native callbacks, event sources and pending open completions
// before closed(id,closedAndDrained), engine reset or destruction. A receipt
// is a backend guarantee, not a timeout. Never recycle callback contexts.
// The native adapter must use fresh, exact bindings, never default endpoints.
class StreamSession final {
public:
    [[nodiscard]] StreamState state() const noexcept {
        return decode(gate_.load(std::memory_order_acquire));
    }
    [[nodiscard]] bool needsClose() const noexcept { return state()>=StreamState::stopping; }

    [[nodiscard]] bool select(DeviceRoute route) noexcept {
        if (ticket_) return false;
        const bool valid=engine_.select(route);
        selected_=valid?route:DeviceRoute{};
        gate_.store(pack(0,valid?StreamState::selected:StreamState::idle),std::memory_order_release);
        return valid;
    }

    // Only a nonzero result permits the adapter to attempt acquisition.
    // The owner must keep this exact ticket with every completion/event.
    [[nodiscard]] Id begin(DeviceRoute visible,const StreamCheck& fresh) noexcept {
        if (state()!=StreamState::selected) return 0;
        if (visible!=selected_ || !permitted(fresh)) {
            resetSelection();
            return 0;
        }
        const auto id=engine_.confirm(visible,true);
        if (!validTicket(id)) {
            resetSelection();
            return 0;
        }
        approved_=fresh.facts;
        ticket_=id;
        gate_.store(pack(id,StreamState::opening),std::memory_order_release);
        return id;
    }

    // Re-read actual native facts after opening. No output can escape from
    // early callbacks; even after this handoff controls start DISARMED.
    [[nodiscard]] bool started(Id id,const StreamCheck& actual) noexcept {
        if (!current(id,StreamState::opening)) return false;
        if (!matches(actual) || !engine_.start(id,{actual.facts.endpoint,
                actual.facts.inputChannels,actual.facts.outputChannels,actual.facts.activePair})) {
            trip(id,StreamState::changed);
            return false;
        }
        // An unplug may win while the owner prepares the engine. Only the CAS
        // below admits a render callback, so no concurrent reset is possible.
        bridge_.armQuiescent(id);
        Id expected=pack(id,StreamState::opening);
        if (gate_.compare_exchange_strong(expected,pack(id,StreamState::live),
                                          std::memory_order_acq_rel)) return true;
        bridge_.revoke(id);
        return false;
    }

    // On topology/clock/permission changes, revoke immediately if the adapter
    // cannot prove continuity. A later replug is NOT a start receipt.
    [[nodiscard]] bool revalidate(Id id,const StreamCheck& fresh) noexcept {
        if (!current(id,StreamState::opening) && !current(id,StreamState::live)) return false;
        if (matches(fresh)) return true;
        trip(id,StreamState::changed);
        return false;
    }
    [[nodiscard]] bool publish(Id id,CallbackControls controls) noexcept {
        if (!current(id,StreamState::live)) return false;
        if (bridge_.publish(id,controls)) return current(id,StreamState::live);
        // Never silently lose a mute/disarm if the UI outruns the driver.
        trip(id,StreamState::controlOverflow);
        return false;
    }

    // No engine mutation or blocking close on the event/render thread.
    bool signalFault(Id id,RouteFault reason) noexcept {
        switch (reason) {
            case RouteFault::busy: return trip(id,StreamState::busy);
            case RouteFault::disconnected: return trip(id,StreamState::disconnected);
            default: return trip(id,StreamState::changed);
        }
    }
    void stop() noexcept {
        if (ticket_) trip(ticket_,StreamState::stopping);
        else resetSelection();
    }

    // A failed/unknown stop is NOT quiescence. No new open, reconfiguration,
    // disposal or recovery by default-device substitution while awaiting it.
    [[nodiscard]] bool closed(Id id,CloseReceipt receipt) noexcept {
        if (!id || id!=ticket_ || !needsClose() || receipt!=CloseReceipt::closedAndDrained)
            return false;
        bridge_.disarm();
        resetSelection();
        return true;
    }

    // Planar buffers only. Any interleaving adapter must be preallocated
    // and match the negotiated plan. On invalidBuffers DROP the native block;
    // aliased outputs may not have been writable. Never repeat a prior block.
    [[nodiscard]] Result process(Id id,std::span<const float* const> capture,
            std::span<float* const> playback,unsigned frames,
            std::span<const float> backingL={},std::span<const float> backingR={}) noexcept {
        const auto silence=[&]() noexcept {
            const bool cleared=DeviceBlock::silenceIfSafe(capture,playback,frames,backingL,backingR);
            return Result{cleared?Status::stopped:Status::invalidBuffers,{}};
        };
        if (!current(id,StreamState::live)) return silence();
        if (capture.size()!=approved_.inputChannels) {
            trip(id,StreamState::badBlock);
            silence();
            return {Status::invalidBuffers,{}};
        }
        const DeviceBlock native(selected_.monoChannel,selected_.frames);
        const auto result=native.process(bridge_,engine_,id,capture,playback,frames,backingL,backingR);
        if (result.status==Status::invalidBuffers) trip(id,StreamState::badBlock);
        else if (result.status==Status::invalidControls) trip(id,StreamState::badControls);
        else if (!current(id,StreamState::live)) return silence();
        return result;
    }
private:
    static_assert(std::atomic<Id>::is_always_lock_free);
    // One lock-free word couples phase and generation; a delayed notification
    // can neither close a replacement stream nor resurrect a revoked one.
    static constexpr unsigned shift=4;
    static constexpr Id mask=(Id{1}<<shift)-1;
    static_assert(static_cast<Id>(StreamState::controlOverflow)<=mask);
    static constexpr bool validTicket(Id id) noexcept {
        return id && id<=(std::numeric_limits<Id>::max()>>shift);
    }
    static constexpr Id pack(Id id,StreamState state) noexcept {
        return (id<<shift)|static_cast<Id>(state);
    }
    static constexpr StreamState decode(Id word) noexcept {
        return static_cast<StreamState>(word&mask);
    }
    bool current(Id id,StreamState expected) const noexcept {
        return validTicket(id) && gate_.load(std::memory_order_acquire)==pack(id,expected);
    }
    bool trip(Id id,StreamState reason) noexcept {
        if (!validTicket(id)) return false;
        // The sole forward transition is opening -> live. Check in that
        // order so a simultaneous successful startup cannot escape a fault.
        Id expected=pack(id,StreamState::opening);
        if (!gate_.compare_exchange_strong(expected,pack(id,reason),std::memory_order_acq_rel)) {
            if (expected!=pack(id,StreamState::live) ||
                !gate_.compare_exchange_strong(expected,pack(id,reason),std::memory_order_acq_rel))
                return false;
        }
        bridge_.revoke(id);
        return true;
    }
    bool permitted(const StreamCheck& check) const noexcept {
        return check.monitoring==Monitoring::reviewedSoftwareOnly &&
            check.facts.endpoint==selected_ && preflight(selected_,check.facts)==PlanState::ready;
    }
    bool matches(const StreamCheck& check) const noexcept {
        return permitted(check) && check.facts.inputChannels==approved_.inputChannels &&
            check.facts.layout==approved_.layout && check.facts.clock==approved_.clock;
    }
    void resetSelection() noexcept {
        engine_.stop();
        ticket_=0;
        selected_={};
        approved_={};
        gate_.store(pack(0,StreamState::idle),std::memory_order_release);
    }
    Engine engine_;
    CallbackBridge bridge_;
    std::atomic<Id> gate_{pack(0,StreamState::idle)};
    DeviceRoute selected_{};
    StreamFacts approved_{};
    Id ticket_{};
};
}
