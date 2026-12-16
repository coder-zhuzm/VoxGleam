#pragma once
#include "core/routing/external_stream_sink.hpp"
#include "core/routing/take_graph.hpp"

namespace voxgleam::routing {

// Connection between two existing, separately authorized graphs. A native
// owner pins the subscription used in the exact external Sink Request and
// keeps it scoped to that pair of callbacks until detached and drained.
// The recording/local owner is never mutated by the secondary output leg.
struct ExternalSubscription {
    rack::Id sourceEpoch{}, sinkEpoch{}, tapTopology{};
    [[nodiscard]] explicit operator bool() const noexcept {
        return sourceEpoch && sinkEpoch && tapTopology;
    }
};
struct TimedRackBlock {
    rack::Id sourceEpoch{}, tapTopology{};
    external_sink::fifo::Stamp stamp; // actual source clock, not the sink stamp
    GraphBlock source;
};
struct FanoutResult {
    GraphResult local;
    external_sink::Feed external{external_sink::Feed::ignored};
};

// No device opens, D4/D5 permission changes, registrations, file I/O, or
// embedded worker. A source callback invokes renderSource once; the separate
// sink callback invokes renderExternal with its independently verified stamp.
// All owner calls (authorize, request take/stop, service, detach) stay on the
// underlying owners, following their own quiescence receipts.
class IndependentOutput final {
public:
    IndependentOutput(TakeGraph& local,external_sink::Sink& sink) noexcept
        : local_(local), sink_(sink) {}

    [[nodiscard]] FanoutResult renderSource(const TimedRackBlock& b,DualOutputs localOutput,
                                           const DualControls& controls,
                                           ExternalSubscription sub={}) noexcept {
        const auto id=b.sourceEpoch;
        const bool timed=b.stamp.known && !b.stamp.discontinuity &&
                         b.stamp.firstFrame==b.source.firstFrame;
        if (!timed) (void)local_.revoke(id); // only the matching primary epoch
        auto shared=local_.render(id,b.source,localOutput,controls);
        // Unavailable/failed secondary must not suppress valid local output
        // or change the file writer's result. The file uses pre-monitor taps.
        if (!shared.usable() || !maySubmitLocal(id) || !sub ||
            sub.sourceEpoch!=id) return {shared};
        const auto& taps=b.source.taps;
        const auto fed=sink_.feed({sub.sinkEpoch,id,b.tapTopology,b.stamp,
                                  taps.voice,taps.backingLeft,taps.backingRight,
                                  taps.wetLeft,taps.wetRight});
        return {shared,fed};
    }

    [[nodiscard]] external_sink::Delivery renderExternal(ExternalSubscription sub,
                                                         external_sink::SinkBlock b) noexcept {
        // Clear known buffers without using this block in the live FIFO when
        // the source lease vanished or this callback names the wrong lease.
        // The owner's separate invalidate/close proof retires the sink; this
        // callback never tries to stop the primary device or swap endpoints.
        if(!sub || sub.sinkEpoch!=b.sinkEpoch || !maySubmitLocal(sub.sourceEpoch))
            return muteExternal(b);
        const auto output=sink_.render(b);
        if(output.use==external_sink::Disposition::audio && !maySubmitExternal(sub))
            return muteExternal(b);
        return output;
    }

    [[nodiscard]] bool maySubmitLocal(rack::Id source) const noexcept {
        return local_.canSubmit(source);
    }
    [[nodiscard]] bool maySubmitExternal(ExternalSubscription sub) const noexcept {
        return sub && local_.canSubmit(sub.sourceEpoch) && sink_.maySubmit(sub.sinkEpoch);
    }

private:
    external_sink::Delivery muteExternal(external_sink::SinkBlock b) noexcept {
        // Sink's stale route sanitizes only known non-overlapping playback
        // spans, without revoking or consuming from the active generation.
        b.sinkEpoch=0;
        return sink_.render(b);
    }

    TakeGraph& local_;
    external_sink::Sink& sink_;
};
} // namespace voxgleam::routing
