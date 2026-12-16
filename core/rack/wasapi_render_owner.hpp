#pragma once

#include "core/rack/async_clock_bridge.hpp"
#include "core/rack/wasapi_preflight.hpp"
#include <new>

namespace voxgleam::rack::wasapi::candidate {
namespace ac=async_clock;
class NativeLabTransfer;
using Epoch=ac::Epoch;
using Qpc=std::uint64_t; // actual WASAPI timestamps in 100 ns, not raw QPC ticks

enum class Approval { absent, visibleHeadphonesSoftwareMonitorOnly };
enum class NativeHealth { unknown, present, denied, busy, driverFault, disconnected, formatMismatch };
enum class Phase { idle, warming, shadowReady, needsClose, sealed };
enum class Verdict {
    stopped, priming, shadowCandidate, stale, unapproved, endpointChanged,
    accessDenied, busy, driverFault, disconnected, formatChanged, invalidClock,
    fifoFault, stabilityTimeout, unstable, invalidSamples, badOrder, submitFailed
};
enum class CloseReceipt { unknown, failed, closedAndDrained };
struct Policy {
    Approval approval{Approval::absent};
    ac::Budget fifo;
};
struct Leg {
    std::wstring_view exact; // exact IMMDevice::GetId from the client-owning adapter
    Flow flow{};
    EngineSnapshot current;
    NativeHealth health{NativeHealth::unknown};
};
struct Observation {
    Leg capture,playback;
    // Route-specific, current authorization and hardware monitoring review.
    // OS/privacy/UAC unknown is NOT consent or a healthy route.
    Approval approval{Approval::absent};
    bool capturePrivacyGranted{};
    bool hardwareDirectMonitoringOff{};
};
struct CaptureTime {
    std::uint64_t firstFrame{};
    Qpc qpc{};
    bool known{}, discontinuity{};
};
struct PlayTime {
    std::uint64_t streamPosition{}, unitsPerSecond{};
    Qpc qpc{};
    std::uint64_t firstSubmittedFrame{};
    unsigned padding{},nativeBufferFrames{};
    // Set only by the native owner after checking actual position, timestamp
    // and padding/submission correlations. A callback counter is not proof.
    bool trustedPositionAndPadding{}, discontinuity{};
};
struct Ticket {
    Epoch epoch{};
    std::uint64_t block{};
    bool operator==(const Ticket&) const = default;
};
struct Report {
    Phase phase{};
    Verdict last{Verdict::stopped};
    ac::Metrics fifo{};
    double observedRelativePpm{}; // two bounded QPC windows, not hardware PLL identity
    float shadowPeak{};           // display-safe magnitude; no PCM escapes
    std::uint64_t shadowBlocks{};
    static constexpr bool nativeAudibleCommit=false;
};

// Entire API belongs to one serialized native worker. No UI/RT callback
// may call it or retain its buffers. Other threads can revoke a CatalogSession
// lease or a std::stop_token; the worker owns closing and the final packet
// submission. No OS handles are acquired here. All output remains silent.
class Owner final {
public:
    Owner()=default;
    Owner(const Owner&)=delete;
    Owner& operator=(const Owner&)=delete;
    ~Owner() { discardCandidate(); destroyBridge(); }

    [[nodiscard]] bool attachQuiescent(Epoch epoch,MetadataBinding binding,Policy p,
        const Inspection& inspected,const Observation& native,std::stop_token stop) noexcept {
        if(phase_!=Phase::idle || !epoch || epoch<=lastEpoch_ || !stop.stop_possible() ||
           stop.stop_requested() || p.approval!=Approval::visibleHeadphonesSoftwareMonitorOnly ||
           invalidBudget(p.fifo) || inspected.status!=InspectStatus::clockUnverified ||
           !inspected.pair) return false;
        bound_.emplace(std::move(binding));
        pair_=*inspected.pair;
        policy_=p;
        stop_=stop;
        last_=check(native);
        if(last_!=Verdict::priming) { bound_.reset(); return false; }
        bridge_=::new (storage_.data()) ac::Bridge{};
        if(!bridge_->configureQuiescent(epoch,p.fifo)) {
            destroyBridge(); bound_.reset(); return false;
        }
        generation_=lastEpoch_=epoch;
        capture_={}; playback_={}; clearWindow();
        token_={}; issued_=0; firstClock_=0; nextFrame_=0; seenPacket_=false;
        numShadow_=0; nativeBufferFrames_=0; peak_=0; ppm_=0; servoGain_=0; metrics_={};
        phase_=Phase::warming;
        return true;
    }

    [[nodiscard]] bool append(Epoch epoch,const Observation& observation,CaptureTime time,
                              std::span<const float> mono) noexcept {
        if(!current(epoch)) return false;
        if(const auto state=check(observation);state!=Verdict::priming) return fault(state);
        if(!time.known || time.discontinuity || !time.qpc ||
            !advance(capture_,{time.firstFrame,time.qpc,policy_.fifo.captureRate}))
            return fault(Verdict::invalidClock);
        const auto accepted=bridge_->push(epoch,{time.firstFrame,true,false},{mono,mono});
        if(accepted!=ac::Code::accepted) return fault(accepted==ac::Code::invalidClock?
                                                     Verdict::invalidClock:Verdict::fifoFault);
        return true;
    }

    // One reservation for one available native packet. It is still silent;
    // copy-to-device is deliberately not implemented. Report ready shadow
    // candidate only after both clocks and FIFO pass the full window.
    [[nodiscard]] Ticket stage(Epoch epoch,const Observation& observation,PlayTime time) noexcept {
        if(!current(epoch)) return {};
        const auto failed=[&](Verdict why) noexcept { (void)fault(why); return Ticket{}; };
        if(const auto state=check(observation);state!=Verdict::priming) return failed(state);
        if(token_.epoch || issued_==std::numeric_limits<std::uint64_t>::max())
            return failed(Verdict::badOrder);
        discardCandidate();
        peak_=0;
        const auto frames=policy_.fifo.renderFrames;
        if(!time.trustedPositionAndPadding || time.discontinuity || !time.qpc ||
            !time.unitsPerSecond || time.nativeBufferFrames<frames || time.nativeBufferFrames>512 ||
            time.padding>time.nativeBufferFrames-frames ||
            (nativeBufferFrames_ && time.nativeBufferFrames!=nativeBufferFrames_) ||
            time.firstSubmittedFrame>std::numeric_limits<Epoch>::max()-frames ||
            (seenPacket_ && time.firstSubmittedFrame!=nextFrame_))
            return failed(Verdict::invalidClock);
        const Tick rt{time.streamPosition,time.qpc,time.unitsPerSecond};
        const auto previous=playback_;
        if(!advance(playback_,rt,true)) return failed(Verdict::invalidClock);
        if(!firstClock_) firstClock_=time.qpc;
        nativeBufferFrames_=time.nativeBufferFrames;
        if((time.qpc-firstClock_)>maxWarmQpc && phase_!=Phase::shadowReady)
            return failed(Verdict::stabilityTimeout);
        const bool sawCapture=capture_.qpc!=0;
        // Capture packet can be observed slightly before or after the render
        // position sample. Compare ages in QPC units, never their positions.
        const bool recentCapture=sawCapture && difference(capture_.qpc,time.qpc)<=maxGapQpc;
        if((sawCapture && !recentCapture) || (previous.qpc && rt.qpc-previous.qpc>maxGapQpc))
            return failed(Verdict::invalidClock);
        const bool moving=previous.qpc!=0 && rt.position>previous.position;
        if(phase_==Phase::shadowReady && (!moving || !recentCapture))
            return failed(Verdict::invalidClock);
        auto l=std::span(left_).first(frames),r=std::span(right_).first(frames);
        const auto pulled=bridge_->pull(epoch,{time.firstSubmittedFrame,true,false},{l,r});
        if(!pulled.outputKnown || (pulled.code!=ac::Code::priming && pulled.code!=ac::Code::ready))
            return failed(pulled.code==ac::Code::invalidClock?Verdict::invalidClock:Verdict::fifoFault);
        const auto m=bridge_->metrics();
        const bool correctionOk=std::abs(m.correctionPpm)<static_cast<int>(policy_.fifo.maxPpm);
        const bool reasonable=m.buffered>=frames && m.buffered<=policy_.fifo.maxFill-frames &&
            m.state==ac::Code::accepted && !m.overruns && !m.underruns && correctionOk;
        if(pulled.code!=ac::Code::ready || !reasonable || !recentCapture || !moving) {
            if(phase_==Phase::shadowReady) return failed(Verdict::unstable);
            clearWindow(); servoGain_=0; discardCandidate();
            last_=Verdict::priming;
        } else {
            if(!window_.capture.qpc) window_={capture_,rt,time.firstSubmittedFrame,time.padding};
            const auto tooLong=capture_.qpc-window_.capture.qpc>3*second ||
                               playback_.qpc-window_.play.qpc>3*second ||
                               time.firstSubmittedFrame-window_.submitted>
                                   static_cast<Epoch>(policy_.fifo.renderRate)*3;
            if(tooLong) {
                if(phase_==Phase::shadowReady) return failed(Verdict::unstable);
                window_={capture_,rt,time.firstSubmittedFrame,time.padding};
            }
            const bool qualified=windowComplete(time.firstSubmittedFrame);
            if(qualified) {
                if(!fitWindow(time.firstSubmittedFrame,time.padding)) {
                    if(phase_==Phase::shadowReady) return failed(Verdict::unstable);
                } else phase_=Phase::shadowReady;
                window_={capture_,rt,time.firstSubmittedFrame,time.padding};
            }
            if(phase_==Phase::shadowReady) {
                if(!makeShadow(l,r)) return failed(Verdict::invalidSamples);
                last_=Verdict::shadowCandidate;
            } else { discardCandidate(); last_=Verdict::priming; }
        }
        token_={epoch,++issued_};
        awaitingAck_=false;
        nextFrame_=time.firstSubmittedFrame+frames;
        seenPacket_=true;
        return token_;
    }

    // Consumes the one reservation immediately before native ReleaseBuffer.
    // Never returns audio, only the shadow judgement. Even on candidate pass
    // the adapter MUST release AUDCLNT_BUFFERFLAGS_SILENT. Recheck lease and
    // exact current native observations here, not just when staging.
    [[nodiscard]] Verdict finalCheck(Ticket t,const Observation& now) noexcept {
        const auto result=takeForFinal(t,now);
        // Preserve the original public shadow-only path; no PCM can escape.
        if(result!=Verdict::stale) discardCandidate();
        return result;
    }

    void nativeReleaseAck(Ticket t,bool sdkReturnedSuccess) noexcept {
        if(!current(t.epoch)) return;
        if(t!=token_ || !awaitingAck_ || !sdkReturnedSuccess) {
            (void)fault(sdkReturnedSuccess?Verdict::badOrder:Verdict::submitFailed); return;
        }
        if(last_==Verdict::shadowCandidate) ++numShadow_;
        token_={}; awaitingAck_=false;
    }

    void nativeFault(Epoch epoch,Verdict why) noexcept {
        if(current(epoch)) {
            if(why==Verdict::stopped || why==Verdict::submitFailed || why==Verdict::endpointChanged ||
               why==Verdict::accessDenied || why==Verdict::disconnected || why==Verdict::busy ||
               why==Verdict::driverFault || why==Verdict::invalidClock)
                (void)fault(why);
            else (void)fault(Verdict::driverFault);
        }
    }
    [[nodiscard]] bool closedAndDrained(Epoch epoch,CloseReceipt receipt) noexcept {
        if(!epoch || epoch!=generation_ || phase_!=Phase::needsClose) return false;
        if(receipt==CloseReceipt::failed) phase_=Phase::sealed;
        if(receipt!=CloseReceipt::closedAndDrained) return false;
        bound_.reset(); stop_={}; phase_=Phase::idle; generation_=0;
        return true;
    }
    [[nodiscard]] Report report() const noexcept {
        return {phase_,last_,bridge_?bridge_->metrics():metrics_,ppm_,peak_,numShadow_};
    }

private:
    friend class NativeLabTransfer; // defined only in the private native owner TU
    [[nodiscard]] Verdict takeForFinal(Ticket t,const Observation& now) noexcept {
        if(!current(t.epoch)) return Verdict::stale;
        if(t!=token_ || awaitingAck_ || !bridge_->accepts(t.epoch)) {
            (void)fault(Verdict::badOrder); return last_;
        }
        if(const auto state=check(now);state!=Verdict::priming) {
            (void)fault(state); return last_;
        }
        awaitingAck_=true;
        return last_;
    }

    struct Tick { Epoch position{}; Qpc qpc{}; std::uint64_t hz{}; };
    struct Window { Tick capture,play; std::uint64_t submitted{}; unsigned padding{}; };
    static constexpr Qpc second=10'000'000, stableQpc=2*second,
        maxGapQpc=second/10,maxWarmQpc=15*second;
    static constexpr float maxPeak=0.125f, monitorGain=0.0625f; // sample peak, not dBTP
    static constexpr unsigned maxCandidateFrames=256;
    static constexpr Epoch difference(Epoch a,Epoch b) noexcept { return a>b?a-b:b-a; }
    static bool invalidBudget(ac::Budget b) noexcept {
        return (b.renderFrames!=128 && b.renderFrames!=256) || b.targetFill<2*b.renderFrames ||
            b.maxFill>1536 || b.maxPpm<25 || b.maxPpm>250;
    }
    [[nodiscard]] bool current(Epoch id) const noexcept {
        return id && id==generation_ && bridge_ &&
            (phase_==Phase::warming || phase_==Phase::shadowReady);
    }
    static Verdict health(NativeHealth h) noexcept {
        switch(h) {
        case NativeHealth::present: return Verdict::priming;
        case NativeHealth::denied: return Verdict::accessDenied;
        case NativeHealth::busy: return Verdict::busy;
        case NativeHealth::disconnected: return Verdict::disconnected;
        case NativeHealth::formatMismatch: return Verdict::formatChanged;
        default: return Verdict::driverFault;
        }
    }
    [[nodiscard]] Verdict check(const Observation& n) const noexcept {
        if(stop_.stop_requested()) return Verdict::stopped;
        if(!bound_ || bound_->captureIdForNativeBinding().empty() ||
            bound_->playbackIdForNativeBinding().empty()) return Verdict::endpointChanged;
        if(const auto reason=health(n.capture.health);reason!=Verdict::priming) return reason;
        if(const auto reason=health(n.playback.health);reason!=Verdict::priming) return reason;
        if(n.capture.exact!=bound_->captureIdForNativeBinding() ||
            n.playback.exact!=bound_->playbackIdForNativeBinding() ||
            n.capture.flow!=Flow::capture || n.playback.flow!=Flow::playback)
            return Verdict::endpointChanged;
        if(!n.capturePrivacyGranted) return Verdict::accessDenied;
        if(n.approval!=policy_.approval || !n.hardwareDirectMonitoringOff) return Verdict::unapproved;
        if(n.capture.current!=pair_.capture || n.playback.current!=pair_.playback ||
            pair_.capture.rate!=policy_.fifo.captureRate || pair_.playback.rate!=policy_.fifo.renderRate ||
            pair_.capture.frames!=policy_.fifo.renderFrames || pair_.playback.frames!=policy_.fifo.renderFrames ||
            pair_.playback.channels!=2 || pair_.playback.channelMask!=3)
            return Verdict::formatChanged;
        return Verdict::priming;
    }
    static bool advance(Tick& old,Tick next,bool allowUnmoved=false) noexcept {
        if(!next.qpc || !next.hz) return false;
        if(old.qpc && (next.hz!=old.hz || next.qpc<=old.qpc ||
            next.position<old.position || (!allowUnmoved && next.position==old.position)))
            return false;
        old=next;
        return true;
    }
    void clearWindow() noexcept { window_={}; }
    [[nodiscard]] bool windowComplete(std::uint64_t submitted) const noexcept {
        const auto parts=submitted-window_.submitted;
        return capture_.qpc-window_.capture.qpc>=stableQpc && playback_.qpc-window_.play.qpc>=stableQpc &&
            parts>=policy_.fifo.renderRate && parts<=static_cast<Epoch>(policy_.fifo.renderRate)*3;
    }
    static double realRateRatio(Tick start,Tick tail) noexcept {
        const auto d=static_cast<double>(tail.position-start.position);
        const auto ticks=static_cast<double>(tail.qpc-start.qpc);
        return d/ticks*static_cast<double>(second)/static_cast<double>(tail.hz);
    }
    [[nodiscard]] bool fitWindow(std::uint64_t submitted,unsigned padding) noexcept {
        const double cap=realRateRatio(window_.capture,capture_);
        const double play=realRateRatio(window_.play,playback_);
        // Both estimates need plausible absolute rates. Compare their ratios
        // on the host QPC axis, not their unrelated hardware starting positions.
        if(!(std::abs(cap-1.0)<.002 && std::abs(play-1.0)<.002)) return false;
        const double deviceFrames=static_cast<double>(playback_.position-window_.play.position)/
            static_cast<double>(playback_.hz)*policy_.fifo.renderRate;
        const double netSubmitted=static_cast<double>(submitted-window_.submitted)-
            (static_cast<double>(padding)-window_.padding);
        if(std::abs(deviceFrames-netSubmitted)>policy_.fifo.renderFrames) return false;
        ppm_=(cap/play-1.0)*1'000'000.0;
        return std::abs(ppm_)<=static_cast<double>(policy_.fifo.maxPpm)*.8;
    }
    [[nodiscard]] bool makeShadow(std::span<float> l,std::span<float> r) noexcept {
        peak_=0;
        const float step=monitorGain/(.005f*static_cast<float>(policy_.fifo.renderRate));
        for(std::size_t i=0;i<l.size();++i) {
            if(!std::isfinite(l[i]) || !std::isfinite(r[i])) return false;
            servoGain_=std::min(servoGain_+step,monitorGain);
            l[i]=std::clamp(l[i]*servoGain_,-maxPeak,maxPeak);
            r[i]=std::clamp(r[i]*servoGain_,-maxPeak,maxPeak);
            peak_=std::max({peak_,std::abs(l[i]),std::abs(r[i])});
        }
        return true;
    }
    static void erase(void* storage,std::size_t n) noexcept {
        auto* bytes=static_cast<volatile std::byte*>(storage);
        for(std::size_t i=0;i<n;++i) bytes[i]=std::byte{};
    }
    void discardCandidate() noexcept {
        erase(left_.data(),sizeof left_); erase(right_.data(),sizeof right_);
    }
    void destroyBridge() noexcept {
        if(!bridge_) return;
        metrics_=bridge_->metrics();
        std::destroy_at(bridge_); bridge_=nullptr;
        erase(storage_.data(),storage_.size());
    }
    [[nodiscard]] bool fault(Verdict reason) noexcept {
        last_=reason; phase_=Phase::needsClose; token_={}; awaitingAck_=false; peak_=0;
        servoGain_=0; clearWindow(); discardCandidate();
        if(bridge_) { (void)bridge_->reportStop(generation_); destroyBridge(); }
        return false;
    }

    alignas(ac::Bridge) std::array<std::byte,sizeof(ac::Bridge)> storage_{};
    ac::Bridge* bridge_{};
    std::array<float,maxCandidateFrames> left_{},right_{};
    std::optional<MetadataBinding> bound_{};
    std::stop_token stop_{};
    InspectedPair pair_{};
    Policy policy_{};
    Tick capture_{},playback_{};
    Window window_{};
    Qpc firstClock_{};
    Ticket token_{};
    Epoch generation_{},lastEpoch_{},nextFrame_{};
    std::uint64_t numShadow_{},issued_{};
    unsigned nativeBufferFrames_{};
    float peak_{},servoGain_{};
    double ppm_{};
    ac::Metrics metrics_{};
    Phase phase_{Phase::idle};
    Verdict last_{Verdict::stopped};
    bool awaitingAck_{},seenPacket_{};
};
}
