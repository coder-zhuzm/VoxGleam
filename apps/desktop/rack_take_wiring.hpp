#pragma once
#include "apps/desktop/rack_take_controller.hpp"
#include "core/rack/scene_assembly.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <limits>
#include <optional>
#include <span>
#include <utility>

namespace desktop {

// Patch point for a *future* released D4/D5 native callback. This binds
// already-approved physical I/O and existing DSP taps; it does not create an
// IOProc, resample, compensate PDC, host a plug-in, or use Engine's final
// output as a surrogate for pre-monitor tracks.
class RackTakeWiring final {
public:
    using Id = voxgleam::rack::Id;
    using Read = std::span<const float>;
    using Write = std::span<float>;
    using Receipt = voxgleam::rack::CloseReceipt;
    using Scene = voxgleam::rack::scene::Assembly;

    struct Pair {
        bool used{};
        unsigned left{},right{}; // explicit zero-based pack slots
        friend bool operator==(const Pair&,const Pair&)=default;
    };
    struct Binding {
        voxgleam::rack::DeviceRoute endpoint; // exact D4 IDs, not UI ordinals
        unsigned inputs{},outputs{};
        Pair monitor,stream;
        Id topology{}; // authorized D5 DSP/tap topology, fixed for the lease
        friend bool operator==(const Binding&,const Binding&)=default;
    };
    struct Approval {
        Id epoch{}; // fresh adapter-issued epoch, scoped to this exact native acquisition
        Binding chosen;
        bool releasedD4{},releasedD5{}; // production gates, NOT experimental/test readiness
        bool captureConsent{},monitorConsent{},streamConsent{};
    };
    struct OpenReceipt {
        Id epoch{};
        Binding observed;
        voxgleam::rack::Clock clock{voxgleam::rack::Clock::unknown};
        bool captureReady{},monitorReady{},streamReady{};
        bool exactRateBlockNativeFloat32{},preparedPlanarView{};
        bool topologyAndTapsReady{};
        bool currentD4Release{},currentD5Release{},currentUserConsent{};
    };
    struct NativeFrame {
        Id epoch{};
        std::uint64_t firstFrame{};
        unsigned frames{};
        bool stampVerified{}; // native input/output sample-time concordance
        std::span<const Read> capture;
        std::span<const Write> render;
    };
    struct RackTaps {
        Id topology{};
        std::uint64_t firstFrame{};
        // Voice is already processed. Only backing is an optional pair.
        Read voice,alignedDry;
        takeRecording::Stereo backing,wet,preMonitorMix;
    };
    enum class Disposition {
        prepared,        // safe buffers produced; still check maySubmit and final D4 gate
        silent,          // validated lanes cleared; submit silence only
        discard          // do NOT touch unsafe buffers; use native discard/silence packet
    };
    struct BlockReceipt {
        Disposition disposition{Disposition::discard};
        takeRouting::GraphDrop reason{takeRouting::GraphDrop::routeClosed};
    };
    struct OwnerView {
        RackTakeBridge::View take;
        // Available only with a still-visible published receipt. Do not
        // synthesize a path or reconstruct an exact frame range from UI time.
        std::optional<std::filesystem::path> published;
    };

    // Workbench owns BOTH app transports using the exact same Scene Assembly
    // and serializes all owner calls. sceneRevision comes from the single
    // workbench transport receipt sequencer, not a new local counter.
    RackTakeWiring(RackTakeBridge& take,Scene& scene) noexcept : take_(take),scene_(scene) {}

    // Owner: before attempting any corresponding native acquisition. Merely
    // records a reviewed choice and makes topology non-editable. No driver IO.
    [[nodiscard]] bool reserveQuiescent(const Approval& a,Id sceneRevision) noexcept {
        if (selected_.epoch || !validApproval(a) || a.epoch<=lastEpoch_ ||
            !publishScene(sceneRevision,voxgleam::rack::scene::TransportPhase::opening)) return false;
        selected_=a;
        lastEpoch_=a.epoch;
        closedReceipt_=false;
        bridgeOwned_=false;
        reason_.store(takeRouting::GraphDrop::none,std::memory_order_release);
        gate_.store(pack(a.epoch,Stage::opening),std::memory_order_release);
        return true;
    }

    // Owner: after native proof, before routing any callback to this graph.
    // A real platform lease is still required; this never reopens a device.
    [[nodiscard]] bool handoffQuiescent(const OpenReceipt& actual,Id sceneRevision) noexcept {
        const auto id=actual.epoch;
        if (!id || id!=selected_.epoch || currentStage(id)!=Stage::opening || bridgeOwned_) return false;
        if(!openedMatches(actual) ||
           !publishScene(sceneRevision,voxgleam::rack::scene::TransportPhase::active)) {
            (void)trip(id,takeRouting::GraphDrop::invalidAudio);
            return false;
        }
        const auto& b=selected_.chosen;
        const takeRouting::Pairs p{b.monitor.used,b.stream.used};
        if(!take_.adoptQuiescent({{id,b.endpoint.rate,b.endpoint.frames,actual.clock,true,p,p},
                                  selected_.captureConsent,
                                  (!p.monitor || selected_.monitorConsent) && (!p.stream || selected_.streamConsent)})) {
            (void)invalidate(id);
            return false;
        }
        bridgeOwned_=true;
        auto expected=pack(id,Stage::opening);
        if(gate_.compare_exchange_strong(expected,pack(id,Stage::live),std::memory_order_acq_rel))
            return true;
        // The device event won during owner preparation. Keep its lease in
        // quarantine and explicitly revoke any concurrently adopted graph.
        (void)take_.invalidate(id);
        return false;
    }

    // Native fault or owner stop. First remove the exact output permit, then
    // revoke graph recording/render. This never writes native memory from
    // the event thread and never resets an unrelated lease.
    [[nodiscard]] bool invalidate(Id id) noexcept {
        return trip(id,takeRouting::GraphDrop::routeClosed);
    }

    // Owner: native close receipt MUST cover the matching handle, IO thread,
    // all events and delayed registrations. Unknown does not release the
    // callback context, deselect devices, or unlock editable topology.
    [[nodiscard]] bool closedQuiescent(Id id,Receipt receipt,Id sceneRevision) noexcept {
        if(!id || id!=selected_.epoch || currentStage(id)!=Stage::revoked ||
           receipt!=Receipt::closedAndDrained) return false;
        if(!closedReceipt_) {
            if(bridgeOwned_ && !take_.closed(id,receipt)) return false;
            closedReceipt_=true;
            bridgeOwned_=false;
        }
        // Do not publish a transport-idle inference from a meter or a muted
        // bus. Both owners release only after their proven common lease drains.
        if(!publishScene(sceneRevision,voxgleam::rack::scene::TransportPhase::stoppedAndDrained))
            return false;
        gate_.store(0,std::memory_order_release);
        selected_={};
        return true;
    }

    // Owner's periodic disk tick. UI continues to submit through the existing
    // RackTakeController; only that explicit start/stop request reaches the
    // graph. The receipt distinguishes recording, draining and successful
    // publication. Writer-only failure never revokes the I/O gate.
    [[nodiscard]] OwnerView serviceOwner() {
        take_.service();
        auto v=take_.view();
        const auto why=reason_.load(std::memory_order_acquire);
        if(v.note==OutputNotice::captureLost) {
            if(why==takeRouting::GraphDrop::discontinuity) v.note=OutputNotice::frameGap;
            else if(why==takeRouting::GraphDrop::invalidAudio) v.note=OutputNotice::invalidAudio;
        }
        std::optional<std::filesystem::path> done;
        if(v.note==OutputNotice::saved && v.frames) done=take_.publishedTake();
        // A new UI intent may supersede a previous result during this read.
        // Without the path, don't report a success to a native caller.
        if(v.note==OutputNotice::saved && !done) {v.note=OutputNotice::unavailable; v.frames=0; v.saved={};}
        return {v,std::move(done)};
    }

    // RT, only one producer; spans point at upstream-validated native or
    // preallocated conversion storage for this callback. No mutex, heap, IO,
    // graph topology changes, permission inference, or destination fallback.
    [[nodiscard]] BlockReceipt render(const NativeFrame& f,const RackTaps& taps) noexcept {
        if(!safeLanes(f,taps)) {
            (void)trip(f.epoch,takeRouting::GraphDrop::invalidAudio);
            return {Disposition::discard,takeRouting::GraphDrop::invalidAudio};
        }
        auto silence=[&](takeRouting::GraphDrop reason) noexcept {
            clearAll(f.render);
            return BlockReceipt{Disposition::silent,reason};
        };
        if(currentStage(f.epoch)!=Stage::live) return silence(takeRouting::GraphDrop::routeClosed);
        const auto& b=selected_.chosen;
        const bool clock=f.stampVerified && f.firstFrame==taps.firstFrame &&
             f.firstFrame <= std::numeric_limits<std::uint64_t>::max()-f.frames;
        if(!clock) {
            (void)trip(f.epoch,takeRouting::GraphDrop::discontinuity);
            return silence(takeRouting::GraphDrop::discontinuity);
        }
        if(f.capture.size()!=b.inputs || f.render.size()!=b.outputs ||
           f.frames!=b.endpoint.frames || taps.topology!=b.topology || !validTaps(taps,f.frames)) {
            (void)trip(f.epoch,takeRouting::GraphDrop::invalidAudio);
            return silence(takeRouting::GraphDrop::invalidAudio);
        }

        const auto output=[&](Pair p)->voxgleam::rack::Output {
            return p.used?voxgleam::rack::Output{f.render[p.left],f.render[p.right]}
                         :voxgleam::rack::Output{};
        };
        // Clear unselected device lanes; hardware padding cannot leak an old
        // block. Read the user-selected raw capture channel without modifying
        // it or grabbing metered/processed monitor data instead.
        for(unsigned i=0;i<f.render.size();++i)
            if(!uses(b.monitor,i) && !uses(b.stream,i)) std::ranges::fill(f.render[i],0.f);
        const takeRouting::GraphBlock block{
            f.firstFrame,f.frames,
            {taps.voice,taps.backing.left,taps.backing.right,taps.wet.left,taps.wet.right,
             f.capture[b.endpoint.monoChannel]},
            taps.alignedDry,taps.preMonitorMix
        };
        const auto result=take_.render(f.epoch,block,{output(b.monitor),output(b.stream)});
        if(!result.usable() || !maySubmit(f.epoch)) {
            const auto why=result.drop==takeRouting::GraphDrop::none
                          ?takeRouting::GraphDrop::routeClosed:result.drop;
            (void)trip(f.epoch,why);
            // Recheck native send gate AFTER returning even on the available
            // native block; already sent samples cannot be taken back.
            return silence(why);
        }
        return {Disposition::prepared,takeRouting::GraphDrop::none};
    }

    [[nodiscard]] bool maySubmit(Id id) const noexcept {
        return currentStage(id)==Stage::live && take_.maySend(id);
    }

private:
    enum class Stage : Id { none,opening,live,revoked };
    static constexpr unsigned shift=2, maxLanes=32;
    static_assert(std::atomic<Id>::is_always_lock_free);
    static_assert(std::atomic<takeRouting::GraphDrop>::is_always_lock_free);
    static bool validId(Id id) noexcept {
        // The already-established RackTakeBridge reserves control bits.
        return id && id<=(std::numeric_limits<Id>::max()>>24);
    }
    [[nodiscard]] bool trip(Id id,takeRouting::GraphDrop why) noexcept {
        if(!validId(id)) return false;
        auto word=pack(id,Stage::opening);
        if(!gate_.compare_exchange_strong(word,pack(id,Stage::revoked),std::memory_order_acq_rel)) {
            if(word!=pack(id,Stage::live) ||
               !gate_.compare_exchange_strong(word,pack(id,Stage::revoked),std::memory_order_acq_rel)) return false;
        }
        reason_.store(why,std::memory_order_release);
        (void)take_.invalidate(id);
        return true;
    }
    static Id pack(Id id,Stage s) noexcept {return (id<<shift)|Id(s);}
    Stage currentStage(Id id) const noexcept {
        if(!validId(id)) return Stage::none;
        const auto w=gate_.load(std::memory_order_acquire);
        return (w>>shift)==id?Stage(w&3u):Stage::none;
    }
    static bool uses(Pair p,unsigned i) noexcept {return p.used && (i==p.left || i==p.right);}
    static bool validApproval(const Approval& a) noexcept {
        const auto& b=a.chosen;
        const auto& d=b.endpoint;
        const auto fits=[&](Pair p) {
            return p.used ? p.left!=p.right && p.left<b.outputs && p.right<b.outputs
                          : p.left==0 && p.right==0;
        };
        return a.releasedD4 && a.releasedD5 && a.captureConsent && validId(a.epoch) &&
            b.topology && d.group && d.capture && d.playback &&
            (d.rate==44100 || d.rate==48000) && (d.frames==128 || d.frames==256) &&
            b.inputs && b.inputs<=maxLanes && d.monoChannel<b.inputs &&
            b.outputs>=2 && b.outputs<=maxLanes && (b.monitor.used || b.stream.used) &&
            (b.monitor.used==a.monitorConsent) && (b.stream.used==a.streamConsent) &&
            fits(b.monitor) && fits(b.stream) &&
            (!b.stream.used || (!uses(b.monitor,b.stream.left) && !uses(b.monitor,b.stream.right)));
    }
    bool openedMatches(const OpenReceipt& a) const noexcept {
        const auto& b=selected_.chosen;
        return a.observed==b && a.clock==voxgleam::rack::Clock::commonCallback &&
            a.captureReady && a.monitorReady==b.monitor.used && a.streamReady==b.stream.used &&
            a.exactRateBlockNativeFloat32 && a.preparedPlanarView && a.topologyAndTapsReady &&
            a.currentD4Release && a.currentD5Release && a.currentUserConsent;
    }
    bool publishScene(Id revision,voxgleam::rack::scene::TransportPhase p) noexcept {
        using namespace voxgleam::rack::scene;
        if(!revision || revision<=sceneRevision_) return false;
        scene_.requireTransportOwners();
        const auto r=TransportReceipt{revision,p};
        if(!scene_.accept(TransportOwner::recording,r) ||
           !scene_.accept(TransportOwner::streaming,r)) return false;
        sceneRevision_=revision;
        return true;
    }
    static bool overlaps(Read a,Read b) noexcept {
        if(a.empty() || b.empty()) return false;
        const std::less<const float*> before;
        return before(a.data(),b.data()+b.size()) && before(b.data(),a.data()+a.size());
    }
    static void clearAll(std::span<const Write> lanes) noexcept {
        for(auto lane:lanes) std::ranges::fill(lane,0.f);
    }
    // Validate ALL driver lanes, including inputs/outputs not chosen by this
    // route, before a write or clear. Form spans only after native bounds and
    // alignment checks; this API cannot certify an untrusted raw pointer.
    static bool safeLanes(const NativeFrame& f,const RackTaps& t) noexcept {
        if((f.frames!=128 && f.frames!=256) || !f.capture.size() || f.capture.size()>maxLanes ||
           f.render.size()<2 || f.render.size()>maxLanes) return false;
        for(auto a:f.capture) if(a.size()!=f.frames) return false;
        const std::array<Read,8> all{t.voice,t.alignedDry,t.backing.left,t.backing.right,
                                      t.wet.left,t.wet.right,t.preMonitorMix.left,t.preMonitorMix.right};
        for(unsigned i=0;i<f.render.size();++i) {
            const auto a=f.render[i];
            if(a.size()!=f.frames) return false;
            for(unsigned j=i+1;j<f.render.size();++j) if(overlaps(a,f.render[j])) return false;
            for(auto c:f.capture) if(overlaps(a,c)) return false;
            for(auto c:all) if(overlaps(a,c)) return false;
        }
        return true;
    }
    static bool validTaps(const RackTaps& t,unsigned n) noexcept {
        const auto stereo=[&](takeRecording::Stereo b){return b.left.size()==n && b.right.size()==n;};
        return t.voice.size()==n && t.alignedDry.size()==n && stereo(t.wet) && stereo(t.preMonitorMix) &&
               (stereo(t.backing) || (t.backing.left.empty() && t.backing.right.empty()));
    }
    RackTakeBridge& take_;
    Scene& scene_;
    std::atomic<Id> gate_{};
    std::atomic<takeRouting::GraphDrop> reason_{takeRouting::GraphDrop::none};
    Approval selected_{}; // frozen across lease and all callbacks/events
    Id lastEpoch_{},sceneRevision_{};
    bool bridgeOwned_{},closedReceipt_{};
};

} // namespace desktop
