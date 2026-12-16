#pragma once
#include "core/rack/processor_chain.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <span>

namespace voxgleam::rack::processors {

// Internal dry-reference alignment for ONE serial stereo insert chain. Only
// the dry lane receives compensation; the wet lane already carries the
// plug-ins' reported delay. This is not a device latency measurement, nor
// DAW-wide compensation, recording alignment, or click-free graph changes.
class Alignment final {
public:
    static constexpr unsigned maxDryFrames=maxReportedChainDelay;

    struct Ticket {
        Id alignment{},route{},chain{};
        bool operator==(const Ticket&) const=default;
    };
    struct Request {
        Id route{},chain{}; // exact reserved native route and published chain
        Format format;     // the same format used in the actual Chain grant
        std::uint64_t firstInputFrame{}; // owner-provided, contiguous clock
        unsigned maxAllowedFrames{maxDryFrames};
        Latency reviewed; // owner snapshot from the completed Chain::Prepared
        CloseReceipt previouslyClosed{CloseReceipt::unknown};
        scene::Activity recording{scene::Activity::unknown},streaming{scene::Activity::unknown};
    };
    enum class ArmError {
        ok,stillOwned,notStopped,wrongFormat,stale,chainUnavailable,changedReport,outOfRange
    };
    struct ArmResult {
        Ticket ticket;
        ArmError error{ArmError::stillOwned};
        explicit operator bool() const noexcept {return error==ArmError::ok;}
    };
    struct Report {
        Format format;
        Latency reportedByChain;
        unsigned addedToDryFrames{};
    };
    enum class Result {
        aligned,priming,revoked,stale,concurrent,invalidBuffers,discontinuity,latencyChanged,chainRejected
    };
    struct Output { StereoOut dry,wet; }; // mutually nonaliasing; neither aliases untouched input
    struct Block {
        Result result{Result::stale};
        // During warm-up both lanes are silent for this many leading frames.
        // Meaningful only for priming/aligned, not a hardware/output timestamp.
        unsigned leadingUnpairedFrames{};
        std::size_t rejectedSlot{slots};
        bool outputWritable{};
    };

    explicit Alignment(Chain& ownedChain) noexcept :chain_(ownedChain) {}
    Alignment(const Alignment&)=delete;
    Alignment& operator=(const Alignment&)=delete;
    // Holding object and referenced Chain must outlive native callbacks AND
    // listener/revoke sources. A discarded epoch is not a drain receipt.
    ~Alignment()=default;

    // Serialized control owner only. Place this object in stable,
    // preallocated storage (about 400 KB), not on the device callback stack.
    // Do not call prepare from an existing stream. This neither arms a device
    // nor constructs processors. It captures the already published chain.
    [[nodiscard]] ArmResult prepare(const Request& request) noexcept {
        const auto fail=[](ArmError error) {return ArmResult{{},error};};
        if (gate_.load(std::memory_order_acquire)!=0) return fail(ArmError::stillOwned);
        if (request.previouslyClosed!=CloseReceipt::closedAndDrained ||
            request.recording!=scene::Activity::idle || request.streaming!=scene::Activity::idle)
            return fail(ArmError::notStopped);
        if (!request.format.valid() ||
            request.firstInputFrame>std::numeric_limits<std::uint64_t>::max()-request.format.frames)
            return fail(ArmError::wrongFormat);
        if (!request.route || !request.chain || request.route<=lastRoute_ ||
            request.chain<=lastChain_ || lastAlignment_==maxEpoch)
            return fail(ArmError::stale);
        if (request.maxAllowedFrames>maxDryFrames ||
            !bounded(request.reviewed,request.maxAllowedFrames))
            return fail(ArmError::outOfRange);
        if (chain_.state()!=Chain::State::ready) return fail(ArmError::chainUnavailable);
        const auto actual=chain_.reportedLatency(request.chain);
        if (!actual) return fail(ArmError::chainUnavailable);
        if (!same(request.reviewed,*actual)) return fail(ArmError::changedReport);

        const auto next=Ticket{++lastAlignment_,request.route,request.chain};
        lastRoute_=request.route;
        lastChain_=request.chain;
        fixed_={next,request.format,*actual,activeSlots(*actual)};
        nextInputFrame_=request.firstInputFrame;
        cursor_=0;
        filled_=0;
        // No ring clear needed: no index is read until every one of the
        // current tap's cells has been overwritten by THIS alignment epoch.
        gate_.store(pack(next.alignment,Phase::ready),std::memory_order_release);
        return {next,ArmError::ok};
    }

    // Control/event thread, not RT. Revoke this alignment BEFORE independently
    // reconfiguring the chain, changing slot bypass, or stopping/swapping the
    // native route; the native owner still owns the upstream and final gates.
    bool revoke(Id id) noexcept {
        if (!validId(id)) return false;
        auto word=gate_.load(std::memory_order_acquire);
        while (epoch(word)==id) {
            const auto s=phase(word);
            if (s==Phase::revoking || s==Phase::revoked || s==Phase::faulted) return true;
            if (s!=Phase::ready && s!=Phase::processing) return false;
            const auto next=s==Phase::ready?Phase::revoked:Phase::revoking;
            if (gate_.compare_exchange_strong(word,pack(id,next),std::memory_order_acq_rel))
                return true;
        }
        return false;
    }

    // Owner only; actual native callback and receiver drain must map to all
    // components of this ticket. Does NOT close or retire the plug-in Chain.
    bool retire(Ticket exact,CloseReceipt actualDrain) noexcept {
        if (!validId(exact.alignment) || actualDrain!=CloseReceipt::closedAndDrained)
            return false;
        const auto word=gate_.load(std::memory_order_acquire);
        if (epoch(word)!=exact.alignment || (phase(word)!=Phase::revoked && phase(word)!=Phase::faulted) ||
            fixed_.ticket!=exact) return false;
        gate_.store(0,std::memory_order_release);
        return true;
    }

    // Control owner only. Return just the current tracked metadata, never a
    // snapshot from a revoked, faulted, or replaced alignment/processor epoch.
    [[nodiscard]] std::optional<Report> internalReport(Ticket exact) const noexcept {
        if (!live(exact.alignment,gate_.load(std::memory_order_acquire)) || exact!=fixed_.ticket)
            return {};
        const auto reply=chain_.reportedLatency(exact.chain);
        if (!reply || !same(*reply,fixed_.latency) ||
            !live(exact.alignment,gate_.load(std::memory_order_acquire))) return {};
        return Report{fixed_.format,*reply,reply->total};
    }

    // Sole serialized render owner for this route. NEVER call Chain::process
    // directly as a wet fall-through while this object owns its output tap.
    // The caller must still apply its actual native epoch at final publication.
    [[nodiscard]] Block process(Ticket exact,std::uint64_t firstFrame,
                                StereoIn dry,Output audible) noexcept {
        const auto writable=validBuffers(dry,audible);
        const auto silence=[&](Result result,std::size_t slot=slots) noexcept {
            if (writable) {
                zero(audible.dry);
                zero(audible.wet);
            }
            return Block{writable?result:Result::invalidBuffers,0,slot,writable};
        };
        const auto id=exact.alignment;
        if (!validId(id)) return silence(Result::stale);
        auto before=pack(id,Phase::ready);
        if (!gate_.compare_exchange_strong(before,pack(id,Phase::processing),std::memory_order_acq_rel)) {
            return silence(before==pack(id,Phase::processing)?Result::concurrent:
                           epoch(before)==id?Result::revoked:Result::stale);
        }

        // This callback pins the immutable plan. No writer touches it until
        // our release AND native owner drain. No bounded work uses a heap,
        // mutex, state API, file, clock API, or programmatic latency renegotiation.
        if (exact!=fixed_.ticket) {
            finish(id,true);
            return silence(Result::stale);
        }
        const auto frames=fixed_.format.frames;
        const auto fail=[&](Result why,std::size_t slot=slots) noexcept {
            auto result=silence(why,slot);
            finish(id,false);
            return result;
        };
        if (!writable || dry.left.size()!=frames) return fail(Result::invalidBuffers);
        if (firstFrame!=nextInputFrame_ || firstFrame>std::numeric_limits<std::uint64_t>::max()-frames)
            return fail(Result::discontinuity);

        auto wetL=std::span(wet_[0]).first(frames);
        auto wetR=std::span(wet_[1]).first(frames);
        const auto processed=chain_.process(exact.chain,dry,{wetL,wetR});
        if (processed.status==AudioStatus::latencyChanged)
            return fail(Result::latencyChanged,processed.slot);
        const auto expected=fixed_.wetExpected?AudioStatus::processed:AudioStatus::dry;
        if (!processed.outputWritable || processed.status!=expected)
            return fail(Result::chainRejected,processed.slot);

        // The processor release can be followed immediately by an asynchronous
        // native stop. Revoke the layer first via the documented owner order.
        // Under the single-render-owner contract Ready is the only continuing
        // chain state; a new chain cannot replace this one before native drain.
        if (gate_.load(std::memory_order_acquire)!=pack(id,Phase::processing)) {
            auto result=silence(Result::revoked);
            finish(id,true);
            return result;
        }
        if (chain_.state()!=Chain::State::ready) return fail(Result::revoked);

        unsigned leading=0;
        const auto delay=fixed_.latency.total;
        if (delay==0) {
            std::copy(dry.left.begin(),dry.left.end(),audible.dry.left.begin());
            std::copy(dry.right.begin(),dry.right.end(),audible.dry.right.begin());
            std::copy(wetL.begin(),wetL.end(),audible.wet.left.begin());
            std::copy(wetR.begin(),wetR.end(),audible.wet.right.begin());
        } else {
            for (unsigned i=0;i<frames;++i) {
                // At first output frame n>=delay, reference is original
                // frame n-delay. Never reuse old ring or early wet tail.
                if (filled_<delay) {
                    ++filled_;
                    ++leading;
                    audible.dry.left[i]=audible.dry.right[i]=0.f;
                    audible.wet.left[i]=audible.wet.right[i]=0.f;
                } else {
                    audible.dry.left[i]=ring_[0][cursor_];
                    audible.dry.right[i]=ring_[1][cursor_];
                    audible.wet.left[i]=wetL[i];
                    audible.wet.right[i]=wetR[i];
                }
                ring_[0][cursor_]=dry.left[i];
                ring_[1][cursor_]=dry.right[i];
                if (++cursor_==delay) cursor_=0;
            }
        }
        nextInputFrame_=firstFrame+frames;
        if (chain_.state()!=Chain::State::ready) return fail(Result::revoked);
        // A revocation during the loop discards the complete pair, rather
        // than publishing either stale dry history or an old wet answer.
        if (!finish(id,true)) return silence(Result::revoked);
        return {leading?Result::priming:Result::aligned,leading,slots,true};
    }

private:
    enum class Phase : Id { vacant,ready,processing,revoking,revoked,faulted };
    struct Plan {
        Ticket ticket;
        Format format;
        Latency latency;
        bool wetExpected{};
    };

    static_assert(std::atomic<Id>::is_always_lock_free);
    static constexpr unsigned shift=3;
    static constexpr Id mask=(Id{1}<<shift)-1;
    static constexpr Id maxEpoch=std::numeric_limits<Id>::max()>>shift;
    static_assert(static_cast<Id>(Phase::faulted)<=mask);
    static constexpr bool validId(Id id) noexcept { return id && id<=maxEpoch; }
    static constexpr Id pack(Id id,Phase s) noexcept { return (id<<shift)|static_cast<Id>(s); }
    static constexpr Id epoch(Id word) noexcept { return word>>shift; }
    static constexpr Phase phase(Id word) noexcept { return static_cast<Phase>(word&mask); }
    static constexpr bool live(Id id,Id word) noexcept {
        return validId(id) && epoch(word)==id &&
            (phase(word)==Phase::ready || phase(word)==Phase::processing);
    }

    bool finish(Id id,bool okay) noexcept {
        auto before=pack(id,Phase::processing);
        if (gate_.compare_exchange_strong(before,pack(id,okay?Phase::ready:Phase::faulted),
                                          std::memory_order_acq_rel)) return okay;
        if (before==pack(id,Phase::revoking))
            gate_.store(pack(id,okay?Phase::revoked:Phase::faulted),std::memory_order_release);
        return false;
    }
    static bool bounded(const Latency& delay,unsigned cap) noexcept {
        unsigned total=0;
        for (const auto& slot:delay.slot) {
            if (!slot.occupied) {
                if (slot.bypassed || slot.reported || slot.contribution) return false;
                continue;
            }
            if (slot.reported>maxReportedChainDelay || slot.contribution!=(slot.bypassed?0u:slot.reported) ||
                slot.contribution>cap-total) return false;
            total+=slot.contribution;
        }
        return delay.total==total;
    }
    static bool same(const Latency& lhs,const Latency& rhs) noexcept {
        if (lhs.total!=rhs.total) return false;
        for (std::size_t i=0;i<slots;++i) {
            const auto a=lhs.slot[i],b=rhs.slot[i];
            if (a.occupied!=b.occupied || a.bypassed!=b.bypassed ||
                a.reported!=b.reported || a.contribution!=b.contribution) return false;
        }
        return true;
    }
    static bool activeSlots(const Latency& delay) noexcept {
        for (const auto& slot:delay.slot) if (slot.occupied && !slot.bypassed) return true;
        return false;
    }
    static void zero(StereoOut out) noexcept {
        std::fill(out.left.begin(),out.left.end(),0.f);
        std::fill(out.right.begin(),out.right.end(),0.f);
    }
    static bool overlaps(std::span<const float> a,std::span<const float> b) noexcept {
        // Mixer already screened empty/malformed spans. std::less supplies a
        // total pointer order even for separate, valid allocations.
        const std::less<const float*> before;
        return before(a.data(),b.data()+b.size()) && before(b.data(),a.data()+a.size());
    }
    static bool validBuffers(StereoIn dry,Output audible) noexcept {
        if (dry.left.empty() || dry.right.empty() ||
            !Mixer::buffersValid({{},dry.left,dry.right},{audible.dry.left,audible.dry.right}) ||
            !Mixer::buffersValid({{},dry.left,dry.right},{audible.wet.left,audible.wet.right})) return false;
        const std::array<std::span<const float>,2> a{audible.dry.left,audible.dry.right};
        const std::array<std::span<const float>,2> b{audible.wet.left,audible.wet.right};
        for (auto left:a) for (auto right:b) if (overlaps(left,right)) return false;
        return true;
    }

    Chain& chain_; // reference only, no refcount or destruction on RT
    Plan fixed_{};
    std::atomic<Id> gate_{0};
    Id lastAlignment_{},lastRoute_{},lastChain_{};
    std::uint64_t nextInputFrame_{};
    unsigned cursor_{},filled_{};
    std::array<std::array<float,maxDryFrames>,2> ring_{};
    std::array<std::array<float,Mixer::maxFrames>,2> wet_{};
};
}
