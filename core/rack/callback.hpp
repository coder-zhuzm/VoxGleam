#pragma once
#include "core/rack/engine.hpp"
#include <atomic>
#include <type_traits>
#include <utility>

namespace voxgleam::rack {
struct CallbackControls { Controls mix; SendAmounts sends; };
static_assert(std::is_trivially_copyable_v<CallbackControls>);

// A device adapter owns Engine, drives process on one device thread, and
// publishes from one control thread. No defaults, sleep, locks, allocation,
// or call into OS devices. Only call armQuiescent after stopping callbacks.
class CallbackBridge final {
    static_assert(std::atomic<Id>::is_always_lock_free);
    static_assert(std::atomic<unsigned>::is_always_lock_free);
    static constexpr unsigned slots=16;
public:
    void armQuiescent(Id token, CallbackControls initial={}) noexcept {
        // Uniqueness from RouteGate. Repeating the last token could resurrect
        // late callbacks after a fault; reject it even while the stream is off.
        active_.store(0,std::memory_order_release);
        reader_.store(0,std::memory_order_relaxed);
        writer_.store(0,std::memory_order_relaxed);
        applied_=initial;
        if (!token || token<=lastToken_) return;
        lastToken_=token;
        active_.store(token,std::memory_order_release);
    }
    void disarm() noexcept { active_.store(0,std::memory_order_release); }
    bool revoke(Id token) noexcept {
        return token && active_.compare_exchange_strong(token,0,std::memory_order_acq_rel);
    }
    bool publish(Id token, CallbackControls state) noexcept {
        if (!token || token!=active_.load(std::memory_order_acquire)) return false;
        const auto w=writer_.load(std::memory_order_relaxed);
        const auto next=(w+1)%slots;
        if (next==reader_.load(std::memory_order_acquire)) return false;
        entries_[w]=state;
        writer_.store(next,std::memory_order_release);
        return true;
    }
    Result process(Engine& engine,Id token,Inputs in,Output out) noexcept {
        return render(token,in,out,[&](const CallbackControls& state) noexcept {
            return engine.process(token,in,out,state.mix,state.sends);
        });
    }

    template<class Render>
    Result render(Id token,Inputs in,Output out,Render&& advance) noexcept {
        static_assert(noexcept(advance(std::declval<const CallbackControls&>())));
        if (!Mixer::buffersValid(in,out)) { revoke(token); return {Status::invalidBuffers,{}}; }
        const auto silence=[&]{
            std::fill(out.left.begin(),out.left.end(),0.f);
            std::fill(out.right.begin(),out.right.end(),0.f);
            return Result{Status::stopped,{}};
        };
        if (!token || token!=active_.load(std::memory_order_acquire)) return silence();
        // Bound work by the index at the start of this block. A producer cannot
        // keep this loop running by publishing while the callback drains it.
        const auto fence=writer_.load(std::memory_order_acquire);
        auto r=reader_.load(std::memory_order_relaxed);
        while (r!=fence) {
            applied_=entries_[r];
            r=(r+1)%slots;
        }
        reader_.store(r,std::memory_order_release);
        const auto result=advance(applied_);
        // Still cannot retract frames already given to the OS on earlier blocks.
        if (token!=active_.load(std::memory_order_acquire)) return silence();
        if (result.status==Status::invalidBuffers || result.status==Status::invalidControls) {
            revoke(token);
            silence();
            return {result.status,{}};
        }
        return result;
    }
private:
    std::atomic<Id> active_{0};
    std::atomic<unsigned> reader_{0},writer_{0};
    Id lastToken_{};
    CallbackControls applied_{};
    std::array<CallbackControls,slots> entries_{};
};
}
