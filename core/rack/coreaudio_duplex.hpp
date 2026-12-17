#pragma once
#include "core/rack/coreaudio_catalog.hpp"
#include "core/rack/coreaudio_backing_port.hpp"
#include "core/rack/stream_session.hpp"
#include <atomic>
#include <chrono>
#include <cmath>
#include <limits>
#include <memory>
#include <optional>

namespace voxgleam::rack::core_audio {

enum class PhysicalTransport { unknown, physical, aggregate, virtualDevice };
enum class Acquisition { ok, busy, rejected };

struct IoFormat {
    unsigned rate{}, frames{}, channels{};
    Layout layout{};
    // Verified HAL virtual ASBD: native-endian, packed linear float32,
    // one frame per packet and exact frame and packet byte counts.
    bool exactNativeFloat32{};
    friend bool operator==(const IoFormat&,const IoFormat&)=default;
};
struct DeviceFacts {
    DuplexCandidate binding;
    PhysicalTransport transport{};
    IoFormat input, output;
    // busy denotes foreign ownership, not this registration's activity.
    bool alive{}, hasExistingMicPermission{}, busy{}, fixedPeriod{};
    // One physical non-aggregate AudioDevice's duplex IOProc, not two
    // callbacks or matching metadata. Also checked in the callback itself.
    bool singleDuplexPath{};
    friend bool operator==(const DeviceFacts&,const DeviceFacts&)=default;
};
struct Snapshot { Catalog catalog; DeviceFacts device; };

struct InputBuffer { std::span<const float> samples; };
struct OutputBuffer { std::span<float> samples; };
struct Cycle {
    std::uint32_t device{};
    std::span<const InputBuffer> input;
    std::span<const OutputBuffer> output;
    double inputSampleTime{},outputSampleTime{};
    bool sampleTimesValid{};
};
// discard -> the native wrapper must suppress this unvalidated block, never
// commit previously rendered data or write beyond OS-declared buffers.
enum class Disposition { written, silence, discard };
class CycleReceiver {
public:
    virtual ~CycleReceiver()=default;
    [[nodiscard]] virtual Disposition cycle(Cycle) noexcept=0;
    virtual void fault(RouteFault) noexcept=0;
};

// Injected HAL contract, not an installed/native backend. Owner methods must
// not throw or request permission/change any setting. Native responsibilities:
// - watch registers all relevant invalidation notifications before start.
// - One IOProc with same object ID for both directions, never a default device.
// - Validate AudioBufferList structure/byte sizes/Float32 pointer alignment
//   before forming valid spans. Only one render thread calls the receiver.
// - Keep a strong receiver ref until IO, event and late open work is fully
//   drained. Uncertain close keeps that ref and excludes another watch. No ref
//   count operations or ownership changes in the render callback.
class DuplexHal {
public:
    virtual ~DuplexHal()=default;
    [[nodiscard]] virtual Snapshot read(const DuplexCandidate&) noexcept=0;
    [[nodiscard]] virtual Acquisition watch(std::uint32_t,std::shared_ptr<CycleReceiver>) noexcept=0;
    // Validate both device and receiver (the registration identity). A failed
    // watch must not acquire/close someone else's stream. A receiver never
    // registered reports closedAndDrained for itself only.
    [[nodiscard]] virtual Acquisition start(std::uint32_t,const CycleReceiver&) noexcept=0;
    [[nodiscard]] virtual CloseReceipt close(std::uint32_t,const CycleReceiver&) noexcept=0;
};

class DuplexMonitor final : public CoreAudioBackingPort {
public:
    using Time = std::chrono::steady_clock::time_point;
    static constexpr auto proofTimeout=std::chrono::seconds(2);

    explicit DuplexMonitor(DuplexHal& hal) noexcept : hal_(hal) {}
    DuplexMonitor(const DuplexMonitor&)=delete;
    DuplexMonitor& operator=(const DuplexMonitor&)=delete;
    ~DuplexMonitor() {
        // No callback references this owner. Failed close quarantines the
        // disarmed receiver at the HAL, where it still excludes replacement.
        (void)stop();
    }
    [[nodiscard]] StreamState state() const noexcept {
        return current_?current_->session.state():StreamState::idle;
    }
    // Owner-observed lower bound, not a driver timestamp or latency sample.
    // Valid only for this live receiver and only after new callback evidence.
    [[nodiscard]] std::optional<Time> callbackEvidenceNotBefore() const noexcept {
        return state()==StreamState::live?evidenceNotBefore_:std::nullopt;
    }
    [[nodiscard]] static bool canUse(const DuplexCandidate& wanted,
            unsigned mic,const Snapshot& snapshot) noexcept {
        const auto& f=snapshot.device;
        const auto format=[&](const IoFormat& io) {
            return io.exactNativeFloat32 && io.rate==wanted.rate && io.frames==wanted.frames &&
                (io.layout==Layout::planarFloat32 || io.layout==Layout::interleavedFloat32);
        };
        return revalidateExact(wanted,snapshot.catalog)==BindResult::ready &&
            f.binding==wanted && f.alive && f.transport==PhysicalTransport::physical &&
            f.hasExistingMicPermission && !f.busy && f.fixedPeriod && f.singleDuplexPath &&
            (wanted.rate==44100 || wanted.rate==48000) && (wanted.frames==128 || wanted.frames==256) &&
            format(f.input) && format(f.output) && f.input.layout==f.output.layout &&
            f.input.channels>mic && f.input.channels<=32 && f.output.channels==2;
    }

    // Owner-only with monotonic timestamps. Never wire this to auto startup,
    // project reopening or refresh. Lease is scoped to this monitor instance.
    [[nodiscard]] Id connect(const DuplexCandidate& chosen,unsigned mic,
            bool userConfirmed,Monitoring monitoring,Time now) noexcept {
        if (current_ || !userConfirmed || monitoring!=Monitoring::reviewedSoftwareOnly ||
            generation_==std::numeric_limits<Id>::max()) return 0;
        const auto before=hal_.read(chosen);
        if (!canUse(chosen,mic,before)) return 0;
        std::shared_ptr<Receiver> candidate;
        try { candidate=std::make_shared<Receiver>(before.device,mic,now); }
        catch (...) { return 0; }
        if (!candidate->prepare()) return 0;
        current_=std::move(candidate);
        const auto lease=++generation_;
        lastTicks_=0; lastProgress_=lastPoll_=now; evidenceNotBefore_.reset();
        const auto watched=hal_.watch(chosen.objectId,current_);
        if (watched!=Acquisition::ok) { abort(watched); return 0; }
        if (!unchanged() || state()!=StreamState::opening) { abort(Acquisition::rejected); return 0; }
        const auto running=hal_.start(chosen.objectId,*current_);
        if (running!=Acquisition::ok) { abort(running); return 0; }
        if (current_->session.needsClose()) { (void)finish(); return 0; }
        return lease;
    }
    // Check two consecutive well-formed full-duplex cycles and fresh facts
    // before live; even then monitoring is separately armed by the user. This
    // does not measure physical clock quality, safety or latency.
    [[nodiscard]] StreamState service(Time now) noexcept {
        if (!current_) return StreamState::idle;
        if (current_->session.needsClose()) return finish();
        if (!unchanged()) { current_->fault(RouteFault::changed); return finish(); }
        const auto count=current_->ticks.load(std::memory_order_acquire);
        const bool progressed=count!=lastTicks_;
        const auto previousPoll=lastPoll_;
        lastPoll_=now; lastTicks_=count;
        if (state()==StreamState::opening) {
            if (now-current_->opened>=proofTimeout) {
                current_->fault(RouteFault::changed); return finish();
            }
            if (count>=2 &&
                !current_->session.started(current_->ticket,current_->check())) {
                current_->fault(RouteFault::changed); return finish();
            }
        }
        if (state()==StreamState::live) {
            if (progressed) {
                lastProgress_=now;
                // The new tick occurred sometime after the preceding sample.
                // Polling does not refresh the label unless that tick advances.
                evidenceNotBefore_=previousPoll;
            }
            if (now-lastProgress_>=proofTimeout) { current_->fault(RouteFault::changed); return finish(); }
        }
        return state();
    }
    [[nodiscard]] bool publish(Id lease,CallbackControls controls) noexcept {
        if (!current_ || !lease || lease!=generation_) return false;
        // Backing inherits the separately reviewed speaker/earphone output;
        // it cannot arm the microphone or change the reviewed device.
        const bool accepted=current_->session.publish(current_->ticket,controls);
        current_->outputReviewed=accepted && controls.mix.armed && !controls.mix.mainMute;
        if (!current_->outputReviewed) current_->backing->stop(current_->confirmed());
        return accepted;
    }
    [[nodiscard]] BackingState backingState() noexcept override {
        if (!hasBackingAuthority()) return {};
        (void)current_->backing->collectRetired();
        return {{generation_,current_->route.rate},current_->backing->position(),current_->backingFrames};
    }
    [[nodiscard]] bool mountBacking(BackingKey key,PreparedRackBacking& pcm) override {
        if (!hasBackingAuthority() || key!=BackingKey{generation_,current_->route.rate}) return false;
        const auto frames=pcm.audio.left.size();
        if (!current_->backing->mount(current_->confirmed(),pcm)) return false;
        current_->backingFrames=frames;
        return true;
    }
    [[nodiscard]] bool controlBacking(BackingKey key,BackingCommand cmd) noexcept override {
        if (!hasBackingAuthority() || key!=BackingKey{generation_,current_->route.rate}) return false;
        auto& lane=*current_->backing;
        const auto route=current_->confirmed();
        switch (cmd.action) {
            case BackingAction::play: return lane.play(route);
            case BackingAction::stop: lane.stop(route); return true;
            case BackingAction::seek: return lane.seek(route,cmd.frame);
            case BackingAction::loop: return lane.loop(route,0,current_->backingFrames,cmd.enabled);
            case BackingAction::remove:
                lane.unmount(route); current_->backingFrames=0; return true;
        }
        return false;
    }
    [[nodiscard]] StreamState stop() noexcept {
        if (!current_) return StreamState::idle;
        current_->backing->revoke(current_->confirmed());
        current_->session.stop();
        return finish();
    }
private:
    struct Receiver final : CycleReceiver {
        Receiver(DeviceFacts f,unsigned mic,Time time)
            : facts(std::move(f)), route{facts.binding.objectId,facts.binding.objectId,facts.binding.objectId,
                facts.binding.rate,facts.binding.frames,mic}, opened(time) {}
        bool prepare() noexcept {
            if (!session.select(route)) return false;
            ticket=session.begin(route,check());
            if (!ticket) return false;
            backing.emplace(session,confirmed()); // before any HAL callback registration
            return true;
        }
        StreamCheck check() const noexcept {
            // Prospectively same IOProc after strict metadata preflight. This
            // is not a started() receipt until the owner observes proof ticks.
            return {{route,facts.input.rate,facts.output.rate,facts.input.frames,facts.output.frames,
                      facts.input.channels,facts.output.channels,facts.input.layout,Clock::commonCallback,true,true,
                      facts.input.layout==Layout::interleavedFloat32},
                    Monitoring::reviewedSoftwareOnly};
        }
        ConfirmedRackOutput confirmed() const noexcept { return {ticket,route}; }
        void fault(RouteFault reason) noexcept override {
            backing->revoke(confirmed());
            (void)session.signalFault(ticket,reason);
        }

        Disposition cycle(Cycle io) noexcept override {
            if (rendering.test_and_set(std::memory_order_acquire)) {
                fault(RouteFault::changed); return Disposition::discard;
            }
            struct Exit { std::atomic_flag& flag; ~Exit(){flag.clear(std::memory_order_release);} } exit{rendering};
            const auto hush=[&]() {
                for (const auto& lane:io.output) std::fill(lane.samples.begin(),lane.samples.end(),0.f);
                return Disposition::silence;
            };
            const bool interleaved=facts.output.layout==Layout::interleavedFloat32;
            const auto n=route.frames;
            if (io.device!=facts.binding.objectId || !safeOutput(io,interleaved,n)) {
                fault(RouteFault::changed); return Disposition::discard;
            }
            const auto phase=session.state();
            if (phase!=StreamState::opening && phase!=StreamState::live) return hush();
            if (!inputShape(io,interleaved,n) || !timeContinuity(io,n)) {
                fault(RouteFault::changed); return hush();
            }
            ticks.fetch_add(1,std::memory_order_release);
            if (phase==StreamState::opening) return hush();

            std::array<const float*,32> inputs{};
            if (interleaved) {
                for (unsigned i=0;i<n;++i)
                    dry[i]=io.input[0].samples[i*facts.input.channels+route.monoChannel];
                inputs[route.monoChannel]=dry.data();
            } else {
                for (unsigned i=0;i<facts.input.channels;++i) inputs[i]=io.input[i].samples.data();
            }
            const std::array<float*,2> outputs=interleaved?std::array{left.data(),right.data()}:
                std::array{io.output[0].samples.data(),io.output[1].samples.data()};
            const auto rendered=backing->process(confirmed(),std::span(inputs).first(facts.input.channels),outputs,n);
            if (rendered.status!=Status::ok || session.state()!=StreamState::live) return hush();
            if (interleaved) {
                for (unsigned i=0;i<n;++i) {
                    io.output[0].samples[2*i]=left[i]; io.output[0].samples[2*i+1]=right[i];
                }
            }
            return session.state()==StreamState::live?Disposition::written:hush();
        }
        const DeviceFacts facts;
        StreamSession session;
        std::optional<RackBackingPlayback> backing;
        bool outputReviewed{}; // serialized owner only
        std::size_t backingFrames{};
        const DeviceRoute route;
        const Time opened;
        Id ticket{};
        static_assert(std::atomic<Id>::is_always_lock_free);
        std::atomic<Id> ticks{};
        std::atomic_flag rendering{};
    private:
        static bool overlap(std::span<const float> a,std::span<const float> b) noexcept {
            if (a.empty() || b.empty()) return false;
            const std::less<const float*> before;
            return before(a.data(),b.data()+b.size()) && before(b.data(),a.data()+a.size());
        }
        static bool safeOutput(Cycle io,bool interleaved,unsigned frames) noexcept {
            if (io.input.size()>32 || io.output.size()!=(interleaved?1U:2U)) return false;
            for (const auto& out:io.output) {
                if (out.samples.size()!=frames*(interleaved?2U:1U)) return false;
                for (const auto& in:io.input) {
                    if (in.samples.size()>32U*frames || overlap(in.samples,out.samples)) return false;
                }
            }
            return interleaved || !overlap(io.output[0].samples,io.output[1].samples);
        }
        bool inputShape(Cycle io,bool interleaved,unsigned frames) const noexcept {
            if (io.input.size()!=(interleaved?1U:facts.input.channels)) return false;
            const auto samples=frames*(interleaved?facts.input.channels:1U);
            return std::all_of(io.input.begin(),io.input.end(),[&](const auto& in) {
                return in.samples.size()==samples;
            });
        }
        bool timeContinuity(Cycle io,unsigned frames) noexcept {
            // Input/output may have different latency offsets; compare the
            // respective increments, not the two absolute sample times.
            const auto plausible=[](double t) {
                return std::isfinite(t) && std::abs(t)<0x1p52;
            };
            if (!io.sampleTimesValid || !plausible(io.inputSampleTime) || !plausible(io.outputSampleTime) ||
                (timeSeen&&(io.inputSampleTime-lastInput!=frames || io.outputSampleTime-lastOutput!=frames)))
                return false;
            timeSeen=true; lastInput=io.inputSampleTime; lastOutput=io.outputSampleTime;
            return true;
        }
        std::array<float,256> dry{},left{},right{};
        bool timeSeen{};
        double lastInput{},lastOutput{};
    };

    [[nodiscard]] bool hasBackingAuthority() const noexcept {
        return current_ && current_->outputReviewed && current_->session.state()==StreamState::live;
    }
    [[nodiscard]] bool unchanged() noexcept {
        const auto next=hal_.read(current_->facts.binding);
        return canUse(current_->facts.binding,current_->route.monoChannel,next) && next.device==current_->facts;
    }
    void abort(Acquisition reason) noexcept {
        current_->fault(reason==Acquisition::busy?RouteFault::busy:RouteFault::changed);
        (void)finish();
    }
    [[nodiscard]] StreamState finish() noexcept {
        const auto failure=state();
        const auto receipt=hal_.close(current_->facts.binding.objectId,*current_);
        if (current_->session.closed(current_->ticket,receipt)) {
            (void)current_->backing->closed(current_->confirmed(),receipt);
            current_.reset();
        }
        return failure; // report diagnosed fault for this owner tick
    }
    DuplexHal& hal_;
    std::shared_ptr<Receiver> current_;
    Id generation_{},lastTicks_{};
    Time lastProgress_{},lastPoll_{};
    std::optional<Time> evidenceNotBefore_;
};
}
