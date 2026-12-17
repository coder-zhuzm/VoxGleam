#pragma once
#include "core/rack/stream_plan.hpp"
#include "core/recording/stem_take.hpp"
#include "core/routing/dual_bus.hpp"
#include <atomic>
#include <memory>
#include <optional>

namespace voxgleam::routing {

// The adapter supplies a fresh ticket only AFTER the device is open and has
// been re-observed. ready pairs have writable, non-overlapping staging lanes
// and belong to this exact common callback. Do not infer this from a driver
// name, container ID, identical settings, or from two separate callbacks.
struct OpenedGraph {
    rack::Id epoch{};
    unsigned rate{}, frames{};
    rack::Clock clock{rack::Clock::unknown};
    bool captureReady{};
    Pairs approved, ready;
};

struct GraphBlock {
    std::uint64_t firstFrame{}; // device timeline, not a UI tick or DSP latency
    unsigned frames{};
    BusTaps taps; // raw/wet taps also feed the writer
    recording::Samples alignedDry;
    recording::Stereo preMonitorMix;
};

enum class TakePhase : unsigned {
    idle, awaitingBlock, capturing, stopRequested,
    ended, writerFault, graphFault
};
enum class TakeStart { requested, notReady, busy, writerRejected };
struct StartAck { TakeStart result{TakeStart::notReady}; recording::TakeStatus writer{recording::TakeStatus::badConfig}; };
struct CompletedTake {
    TakePhase reason;
    recording::TakeReport writer;
    // Absolute, half-open device-clock interval, nonzero length only on success.
    std::uint64_t firstFrame{}, endFrame{};
};
enum class GraphDrop { none, routeClosed, discontinuity, invalidAudio };
struct GraphResult {
    GraphDrop drop{};
    DualResult buses;
    TakePhase take{};
    // False means drop this native block rather than submitting stale output.
    [[nodiscard]] bool usable() const noexcept {
        return drop == GraphDrop::none && buses.status == Status::ok && buses.outputValid;
    }
};

// Thread contract:
// * One serialized owner: connectQuiescent(), requestTake(), requestStop(),
//   service(), closedAndDrained(), destruction. May poll service while streaming.
// * One audio callback owner: render() with exact route epoch and frame stamp.
// * canSubmit(), phase(), revoke() are lock-free and may be called by either
//   or by the device-event thread. Native adapter must also gate final submission.
// * Do not release this graph or rebind after failed/unknown native close.
//   closedAndDrained() is allowed only after the backend guarantees all callbacks
//   AND outstanding device events have returned for this lease. Never simulate
//   a close receipt on a timer. Initialize/cancel/publish files only off RT.
//
// No device opens, driver negotiation, bus-to-channel mapping, locks or
// queue waits in render(). Never send the prior block on any error. Audio
// continues on a writer-only error; a route/timeline error cuts both buses.
// Once the callback acknowledges the exact STOP boundary an already completed
// take may publish; subsequent faults do not invalidate those prior frames.
class TakeGraph final {
public:
    [[nodiscard]] bool connectQuiescent(const OpenedGraph& opened) noexcept {
        if (bound_ || phase() != TakePhase::idle || !opened.captureReady ||
            opened.clock != rack::Clock::commonCallback ||
            opened.approved.monitor != opened.ready.monitor ||
            opened.approved.stream != opened.ready.stream)
            return false;
        if (!buses_.armQuiescent(opened.epoch,opened.rate,opened.frames,opened.ready))
            return false;
        bound_ = opened.epoch;
        rate_ = opened.rate;
        frames_ = opened.frames;
        seenClock_ = false;
        nextFrame_ = 0;
        active_.store(bound_,std::memory_order_release);
        return true;
    }

    [[nodiscard]] bool canSubmit(rack::Id id) const noexcept {
        return id && active_.load(std::memory_order_acquire) == id;
    }
    [[nodiscard]] bool revoke(rack::Id id) noexcept {
        if (!id || !active_.compare_exchange_strong(id,0,std::memory_order_acq_rel)) return false;
        buses_.revoke(id);
        // Do not touch writer/phase: render might still hold the writer.
        return true;
    }
    [[nodiscard]] bool closedAndDrained(rack::Id id) noexcept {
        if (!id || id != bound_ || canSubmit(id)) return false;
        buses_.disarm();
        abandonActiveTake();
        bound_ = 0;
        return true;
    }

    [[nodiscard]] TakePhase phase() const noexcept {
        return phase_.load(std::memory_order_acquire);
    }
    [[nodiscard]] StartAck requestTake(rack::Id id,const std::filesystem::path& dest,
                                      recording::Tracks tracks,bool interruptedRecovery=false) noexcept {
        using recording::TakeStatus;
        if (!canSubmit(id)) return {TakeStart::notReady,TakeStatus::badConfig};
        if (phase() != TakePhase::idle) return {TakeStart::busy,TakeStatus::capturing};
        try {
            auto take = std::make_unique<recording::StemTake>(dest,
                        recording::TakeConfig{rate_,std::nullopt,tracks,interruptedRecovery});
            if (take->status() != TakeStatus::capturing)
                return {TakeStart::writerRejected,take->status()};
            if (!canSubmit(id)) return {TakeStart::notReady,TakeStatus::cancelled};
            writer_ = std::move(take);
        } catch (...) {
            return {TakeStart::writerRejected,TakeStatus::openFailed};
        }
        first_ = end_ = 0;
        recorded_ = false;
        setPhase(TakePhase::awaitingBlock);
        return {TakeStart::requested,TakeStatus::capturing};
    }

    [[nodiscard]] bool requestStop(rack::Id id) noexcept {
        if (!canSubmit(id)) return false;
        auto p = phase();
        while (p == TakePhase::awaitingBlock || p == TakePhase::capturing)
            if (phase_.compare_exchange_strong(p,TakePhase::stopRequested,
                                                std::memory_order_acq_rel)) return true;
        return p == TakePhase::stopRequested;
    }

    // Owner-consumer only. A write error is latched by StemTake and exposed
    // after RT acknowledges it (or after a verified native close detaches RT).
    // Never touch writer_ after transition back to idle until a new request.
    [[nodiscard]] std::optional<CompletedTake> service() noexcept {
        const auto p = phase();
        if (p == TakePhase::idle) return {};
        if (inProgress(p)) {
            writer_->drain();
            return {};
        }
        CompletedTake done{p, p == TakePhase::ended ? writer_->finish(end_)
                                                     : writer_->cancel()};
        if (done.writer.status == recording::TakeStatus::published) {
            done.firstFrame = first_;
            done.endFrame = end_;
        }
        writer_.reset();
        setPhase(TakePhase::idle);
        return done;
    }

    [[nodiscard]] GraphResult render(rack::Id id,const GraphBlock& b,DualOutputs out,
                                    const DualControls& c) noexcept {
        // Additional recording taps are read-only, including on stopped paths.
        if (overlapsRecording(b,out)) {
            if (id && id == bound_) failRoute(id);
            return {GraphDrop::invalidAudio,{Status::invalidBuffers,false,{},{}},phase()};
        }
        if (!canSubmit(id)) return reject(id,b,out,GraphDrop::routeClosed);
        if (b.frames != frames_ ||
            b.firstFrame > std::numeric_limits<std::uint64_t>::max()-frames_ ||
            (seenClock_ && b.firstFrame != nextFrame_)) {
            failRoute(id);
            return reject(id,b,out,GraphDrop::discontinuity);
        }
        // Snapshot the action at the callback boundary. A concurrent STOP
        // cannot split a block, and no partially built file may be published.
        const auto pending = phase();
        const auto mix = buses_.render(id,b.taps,out,c);
        if (mix.status != Status::ok) {
            failRoute(id);
            return {mix.status == Status::stopped ? GraphDrop::routeClosed : GraphDrop::invalidAudio,
                    mix,phase()};
        }
        if (!canSubmit(id)) return reject(id,b,out,GraphDrop::routeClosed);
        seenClock_ = true;
        nextFrame_ = b.firstFrame + b.frames;
        recordBoundary(pending,b);
        if (!canSubmit(id)) return reject(id,b,out,GraphDrop::routeClosed);
        return {GraphDrop::none,mix,phase()};
    }

private:
    static_assert(std::atomic<TakePhase>::is_always_lock_free);
    static_assert(std::atomic<rack::Id>::is_always_lock_free);
    static bool inProgress(TakePhase p) noexcept {
        return p == TakePhase::awaitingBlock || p == TakePhase::capturing ||
               p == TakePhase::stopRequested;
    }
    void setPhase(TakePhase p) noexcept { phase_.store(p,std::memory_order_release); }
    void abandonActiveTake() noexcept {
        if (inProgress(phase())) setPhase(TakePhase::graphFault);
    }
    void failRoute(rack::Id id) noexcept {
        if (id && id == bound_) {
            (void)revoke(id);
            // Even if another thread revoked first, silence immediately.
            buses_.revoke(id);
            abandonActiveTake();
        }
    }
    GraphResult reject(rack::Id id,const GraphBlock& b,DualOutputs out,GraphDrop why) noexcept {
        if (id && id == bound_) failRoute(id);
        // With an inactive epoch DualBus only clears writable, non-overlapping
        // lanes. If it cannot clear, its result explicitly says to DROP.
        return {why,buses_.render(id,b.taps,out,{}),phase()};
    }

    static bool overlaps(recording::Samples a,recording::Samples b) noexcept {
        if (a.empty() || b.empty()) return false;
        const std::less<const float*> before;
        return before(a.data(),b.data()+b.size()) && before(b.data(),a.data()+a.size());
    }
    static bool overlapsRecording(const GraphBlock& b,DualOutputs out) noexcept {
        for (auto lane : {out.monitor.left,out.monitor.right,out.stream.left,out.stream.right})
            if (overlaps(lane,b.alignedDry) || overlaps(lane,b.preMonitorMix.left) ||
                overlaps(lane,b.preMonitorMix.right)) return true;
        return false;
    }
    void recordBoundary(TakePhase p,const GraphBlock& b) noexcept {
        if (!inProgress(p)) return; // Even if an owner accepted a new start mid-block.
        if (writer_->status() != recording::TakeStatus::capturing) {
            setPhase(TakePhase::writerFault);
            return;
        }
        if (p == TakePhase::stopRequested) {
            end_ = recorded_ ? b.firstFrame : first_;
            setPhase(TakePhase::ended); // final access to this take on RT
            return;
        }
        if (p == TakePhase::awaitingBlock) {
            if (!phase_.compare_exchange_strong(p,TakePhase::capturing,std::memory_order_acq_rel)) return;
            first_ = b.firstFrame;
            recorded_ = true;
        }
        if (!writer_->push({b.firstFrame,b.frames,b.taps.raw,b.alignedDry,
                            {b.taps.wetLeft,b.taps.wetRight},b.preMonitorMix}))
            setPhase(TakePhase::writerFault); // worker closes and deletes partial output
    }

    DualBus buses_;
    std::atomic<rack::Id> active_{0};
    std::atomic<TakePhase> phase_{TakePhase::idle};
    rack::Id bound_{}; // owner writes only with callbacks+events detached
    unsigned rate_{}, frames_{};
    bool seenClock_{};
    std::uint64_t nextFrame_{};
    std::unique_ptr<recording::StemTake> writer_; // protected by phase handshakes
    bool recorded_{};
    std::uint64_t first_{}, end_{};
};

} // namespace voxgleam::routing
