#pragma once
#include "core/rack/scene.hpp"
#include "core/rack/stream_session.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <utility>

namespace voxgleam::rack::processors {

// Opt-in processor graph contract only. No factory implementation, scanner,
// user path, device ownership or third-party loader is compiled into it.
// Instances called below still run in the caller's process. This is neither
// a safety sandbox nor a guarantee that vendor DSP is real-time-safe.
enum class Enablement { disabled, isolatedExplicitSession };
enum class Consent { unspecified, confirmedExactConfiguration };
constexpr std::size_t slots=scene::slotCount;
constexpr unsigned maxReportedChainDelay=48000; // one upper bound in samples, not PDC
constexpr float signalGuard=8.f;                 // bad-sample guard, NOT a limiter

struct Format {
    unsigned rate{},frames{}; // exact planar stereo; not negotiable in render()
    bool operator==(const Format&) const=default;
    [[nodiscard]] bool valid() const noexcept {
        return (rate==44100 || rate==48000) && (frames==128 || frames==256);
    }
};
struct Revision {
    Id session{},scene{},catalog{},ownerGate{}; // trusted owner values, never reused
    bool operator==(const Revision&) const=default;
    [[nodiscard]] bool valid() const noexcept { return session && scene && catalog && ownerGate; }
    [[nodiscard]] bool sameSceneContext(Revision now) const noexcept {
        return session==now.session && scene==now.scene && catalog==now.catalog;
    }
};
struct OwnerView {
    Revision revision;
    scene::Inventory inventory;
    scene::Activity recording{scene::Activity::unknown},streaming{scene::Activity::unknown};
    CloseReceipt nativeAudio{CloseReceipt::unknown};
    [[nodiscard]] bool quiescent() const noexcept {
        return revision.valid() && nativeAudio==CloseReceipt::closedAndDrained &&
            recording==scene::Activity::idle && streaming==scene::Activity::idle;
    }
};
// Mint only from the mapped native route's positive close/drain result;
// matching this chain epoch is not a substitute for closing the OS handle.
struct DrainProof {
    Id session{},chainEpoch{};
    CloseReceipt nativeAudio{CloseReceipt::unknown};
};
struct Grant {
    Id serial{}; // single-use, monotonically issued by the serialized owner
    Revision revision;
    Format format;
    std::array<std::optional<scene::Insert>,slots> reviewed; // exact existing snapshot; not a new archive
    Consent consent{Consent::unspecified};
};
struct PreparedLayout {
    Format format;
    unsigned inputs{},outputs{};
    unsigned latency{};
    bool realtimeContract{}; // explicit backend declaration, not measured proof
};
struct BlockReport {
    bool accepted{};
    std::optional<unsigned> reportedLatency; // cached frame count, never query a control API here
};
struct Latency {
    struct Slot {
        bool occupied{},bypassed{};
        unsigned reported{},contribution{};
    };
    std::array<Slot,slots> slot;
    unsigned total{}; // serial sum of enabled slots ONLY, not alignment/round-trip delay
};

class Chain;
class ExactLoad final {
public:
    ExactLoad(const ExactLoad&)=delete;
    ExactLoad& operator=(const ExactLoad&)=delete;
    [[nodiscard]] const scene::PluginKey& identity() const noexcept { return key_; }
    [[nodiscard]] Revision revision() const noexcept { return revision_; }
    [[nodiscard]] Id grantSerial() const noexcept { return serial_; }
    [[nodiscard]] std::size_t slot() const noexcept { return slot_; }
private:
    friend class Chain;
    ExactLoad(scene::PluginKey key,Revision revision,Id serial,std::size_t slot) noexcept
        :key_(key),revision_(revision),serial_(serial),slot_(slot) {}
    scene::PluginKey key_;
    Revision revision_;
    Id serial_;
    std::size_t slot_;
};

class Processor {
public:
    virtual ~Processor()=default; // destruction only on the serialized control owner
    [[nodiscard]] virtual scene::PluginKey identity() const noexcept=0;

    // Both run before handoff, on the owner. An empty state uses the freshly
    // created processor's defaults (Chain never passes empty to restore).
    virtual bool restore(std::span<const std::uint8_t>)=0;
    [[nodiscard]] virtual std::optional<PreparedLayout> prepare(Format exact)=0;

    // Called only with a fully retired, non-faulted graph and an explicit
    // stopped owner request. Bytes are an opaque continuation of scene::Insert.
    virtual bool capture(scene::Bytes&)=0;

    // Called from the sole audio owner. No resize, release, blocking,
    // allocation, file, notification or state restoration in this method.
    // Do not retain either span after returning. A backend that cannot
    // honor this contract must not opt in at prepare().
    [[nodiscard]] virtual BlockReport render(std::span<float> left,std::span<float> right) noexcept=0;
};
class ExactFactory {
public:
    virtual ~ExactFactory()=default;
    // Nonempty state is not authorized merely by approving the binary.
    // Check exact opaque bytes against an independently trusted local receipt
    // for the same identity. Do not parse them with vendor code during this
    // check. Unproven archive state is refused; defaults need no state receipt.
    [[nodiscard]] virtual bool approvesState(const ExactLoad&,std::span<const std::uint8_t>) {
        return false;
    }
    // Independently verify the current loaded binary + full class UID against
    // the trusted catalog/loader lease immediately BEFORE loading. Refuse
    // while revoked, across versions, or on path/fingerprint ambiguity.
    // ExactLoad is a call-scoped permission, not a path and not durable.
    [[nodiscard]] virtual std::unique_ptr<Processor> create(const ExactLoad&)=0;
};

enum class BuildError {
    ok,disabled,stale,notQuiescent,notConfirmed,wrongFormat,unresolved,alreadyActive,
    missingInstance,wrongIdentity,stateNotApproved,restoreFailed,formatRejected,latencyLimit,ownerFailure
};
struct BuildStatus {
    BuildError error{};
    std::size_t slot{slots};
    scene::Error identityError{};
    explicit operator bool() const noexcept {return error==BuildError::ok;}
};
enum class AudioStatus {
    processed,dry,silent,stale,concurrent,invalidBuffers,invalidInput,pluginFault,latencyChanged,invalidOutput
};
struct AudioResult {
    AudioStatus status{AudioStatus::silent};
    std::size_t slot{slots};
    // False requires the device adapter to drop the block, never replay old
    // data. Invalid alias/length spans must not be written or cleared.
    bool outputWritable{};
};
struct StereoIn { std::span<const float> left,right; };
struct StereoOut { std::span<float> left,right; };

class Chain final {
    struct Plan {
        Format format;
        Revision revision;
        Id serial{};
        std::array<std::optional<scene::Insert>,slots> reviewed;
        std::array<std::unique_ptr<Processor>,slots> instances;
        Latency delay{};
        std::array<std::array<float,Mixer::maxFrames>,2> scratch{};
    };

public:
    enum class State : Id { vacant,ready,inCallback,revoking,revoked,faulted };
    class Prepared final {
    public:
        Prepared(Prepared&&) noexcept=default;
        Prepared& operator=(Prepared&&) noexcept=default;
        Prepared(const Prepared&)=delete;
        Prepared& operator=(const Prepared&)=delete;
        [[nodiscard]] BuildStatus status() const noexcept { return status_; }
        [[nodiscard]] std::optional<Latency> latency() const noexcept {
            return plan_?std::optional<Latency>(plan_->delay):std::nullopt;
        }
    private:
        friend class Chain;
        explicit Prepared(BuildStatus status) :status_(status) {}
        Prepared(const Chain* owner,std::unique_ptr<Plan> plan)
            :origin_(owner),plan_(std::move(plan)) {}
        const Chain* origin_{};
        std::unique_ptr<Plan> plan_;
        BuildStatus status_;
    };

    explicit Chain(Enablement mode=Enablement::disabled) noexcept :mode_(mode) {}
    Chain(const Chain&)=delete;
    Chain& operator=(const Chain&)=delete;
    // Keep Chain alive until the native owner positively joins every callback
    // and listener, including callbacks that will be rejected as stale.
    ~Chain()=default;

    // Single serialized control owner. No processing or transport startup.
    // Check the current scene and independent approved inventory BEFORE
    // invoking the factory, not after hearing/instantiating a same-name plug-in.
    [[nodiscard]] Prepared prepare(const scene::Scene& current,const OwnerView& fresh,
                                   const Grant& grant,ExactFactory& factory) {
        const auto fail=[](BuildError error,std::size_t slot=slots,scene::Error id={}) {
            return Prepared(BuildStatus{error,slot,id});
        };
        if (mode_!=Enablement::isolatedExplicitSession) return fail(BuildError::disabled);
        if (active_) return fail(BuildError::alreadyActive);
        if (!fresh.quiescent()) return fail(BuildError::notQuiescent);
        if (grant.consent!=Consent::confirmedExactConfiguration || !grant.serial)
            return fail(BuildError::notConfirmed);
        if (grant.revision!=fresh.revision || grant.serial<=lastGrant_ || grant.reviewed!=current.slots)
            return fail(BuildError::stale);
        if (!grant.format.valid()) return fail(BuildError::wrongFormat);
        if (auto r=scene::resolve(current,fresh.inventory); !r)
            return fail(BuildError::unresolved,r.slot,r.error);
        lastGrant_=grant.serial; // consumed even if exact loading later fails
        try {
            auto plan=std::make_unique<Plan>();
            plan->revision=fresh.revision;
            plan->serial=grant.serial;
            plan->format=grant.format;
            plan->reviewed=current.slots;
            for (std::size_t i=0;i<slots;++i) {
                const auto& item=plan->reviewed[i];
                if (!item || item->state.empty()) continue;
                ExactLoad permission(item->key,fresh.revision,grant.serial,i);
                if (!factory.approvesState(permission,item->state))
                    return fail(BuildError::stateNotApproved,i);
            }
            for (std::size_t i=0;i<slots;++i) {
                const auto& item=plan->reviewed[i];
                if (!item) continue;
                ExactLoad permission(item->key,fresh.revision,grant.serial,i);
                auto made=factory.create(permission);
                if (!made) return fail(BuildError::missingInstance,i);
                if (made->identity()!=item->key) return fail(BuildError::wrongIdentity,i);
                if (!item->state.empty() && !made->restore(item->state))
                    return fail(BuildError::restoreFailed,i);
                const auto shape=made->prepare(grant.format);
                if (!shape || shape->format!=grant.format || shape->inputs!=2 ||
                    shape->outputs!=2 || !shape->realtimeContract)
                    return fail(BuildError::formatRejected,i);
                const auto report=shape->latency;
                const auto activeDelay=item->bypass?0u:report;
                if (report>maxReportedChainDelay || activeDelay>maxReportedChainDelay-plan->delay.total)
                    return fail(BuildError::latencyLimit,i);
                plan->delay.slot[i]={true,item->bypass,report,activeDelay};
                plan->delay.total+=activeDelay;
                plan->instances[i]=std::move(made);
            }
            return Prepared(this,std::move(plan));
        } catch (...) {
            return fail(BuildError::ownerFailure);
        }
    }

    // All-or-nothing handoff after a fresh stopped/closed receipt. Return the
    // new epoch for callbacks only (this is NOT an audio endpoint arm token).
    // Existing callbacks must be joined before replacing the physical route.
    [[nodiscard]] Id publish(Prepared& staged,const scene::Scene& current,const OwnerView& fresh) {
        if (mode_!=Enablement::isolatedExplicitSession || active_ || !staged.plan_ ||
            staged.origin_!=this || !fresh.quiescent() || staged.plan_->revision!=fresh.revision ||
            staged.plan_->serial!=lastGrant_ || staged.plan_->reviewed!=current.slots ||
            gate_.load(std::memory_order_acquire)!=0 || lastEpoch_==maxEpoch ||
            !scene::resolve(current,fresh.inventory)) return 0;
        active_=std::move(staged.plan_);
        lastFault_={};
        const auto id=++lastEpoch_;
        gate_.store(pack(id,State::ready),std::memory_order_release);
        return id;
    }

    [[nodiscard]] State state() const noexcept {
        return phase(gate_.load(std::memory_order_acquire));
    }

    // Control/event thread only. Render never spins on this loop. Revoking
    // a running callback prevents publication when it returns; it cannot
    // interrupt vendor DSP that is blocked or retract frames already given to OS.
    bool revoke(Id id) noexcept {
        if (!validId(id)) return false;
        auto word=gate_.load(std::memory_order_acquire);
        while (epoch(word)==id) {
            const auto stage=phase(word);
            if (stage==State::revoked || stage==State::revoking || stage==State::faulted)
                return true;
            if (stage!=State::ready && stage!=State::inCallback) return false;
            const auto next=stage==State::ready?State::revoked:State::revoking;
            if (gate_.compare_exchange_strong(word,pack(id,next),std::memory_order_acq_rel))
                return true;
        }
        return false;
    }

    [[nodiscard]] std::optional<Latency> reportedLatency(Id id) const noexcept {
        // Owner only; metadata immutable throughout the active graph lifetime.
        const auto word=gate_.load(std::memory_order_acquire);
        if (active_ && epoch(word)==id &&
            (phase(word)==State::ready || phase(word)==State::inCallback))
            return active_->delay;
        return {};
    }

    [[nodiscard]] std::optional<AudioResult> fault(Id id) const noexcept {
        // Owner only; the fault writer publishes it at the last release.
        return validId(id) && gate_.load(std::memory_order_acquire)==pack(id,State::faulted)
            ?std::optional<AudioResult>(lastFault_):std::nullopt;
    }

    // Optional explicit capture before retirement. Return a replacement Scene
    // draft only when all same-identity slots serialize. The real Editor still
    // performs its independent reviewed commit. Faulted graphs are never read.
    [[nodiscard]] std::optional<scene::Scene> captureClosed(
        DrainProof closed,const scene::Scene& current,const OwnerView& fresh) {
        const auto id=closed.chainEpoch;
        if (!validId(id) || gate_.load(std::memory_order_acquire)!=pack(id,State::revoked) ||
            !active_ || !fresh.quiescent() || !active_->revision.sameSceneContext(fresh.revision) ||
            closed.session!=active_->revision.session || closed.nativeAudio!=CloseReceipt::closedAndDrained ||
            active_->reviewed!=current.slots || !scene::resolve(current,fresh.inventory)) return {};
        try {
            auto draft=current;
            for (std::size_t i=0;i<slots;++i) {
                if (!draft.slots[i]) continue;
                scene::Bytes opaque;
                auto& instance=active_->instances[i];
                if (!instance || instance->identity()!=draft.slots[i]->key ||
                    !instance->capture(opaque) || opaque.size()>scene::maxSlotBytes) return {};
                draft.slots[i]->state=std::move(opaque);
            }
            if (!scene::resolve(draft,fresh.inventory)) return {};
            return draft;
        } catch (...) { return {}; }
    }

    // Owner only. Do not let Ready turn into destruction. Revoke, let the
    // acquired callback leave, and get the actual native drain receipt first.
    bool retire(DrainProof receipt) noexcept {
        const auto id=receipt.chainEpoch;
        if (!validId(id) || !active_ || receipt.session!=active_->revision.session ||
            receipt.nativeAudio!=CloseReceipt::closedAndDrained) return false;
        const auto word=gate_.load(std::memory_order_acquire);
        if (epoch(word)!=id || (phase(word)!=State::faulted && phase(word)!=State::revoked)) return false;
        active_.reset();
        gate_.store(0,std::memory_order_release);
        return true;
    }

    [[nodiscard]] AudioResult process(Id id,StereoIn input,StereoOut output) noexcept {
        // Validate spans before any write: aliased or malformed outputs must
        // be dropped by the caller, not cleared through a raw input alias.
        const bool cleanBuffers=!input.left.empty() && !input.right.empty() &&
            Mixer::buffersValid({{},input.left,input.right},{output.left,output.right});
        const auto silence=[&]() noexcept {
            if (!cleanBuffers) return;
            std::fill(output.left.begin(),output.left.end(),0.f);
            std::fill(output.right.begin(),output.right.end(),0.f);
        };
        const auto blocked=[&](AudioStatus reason) noexcept {
            silence();
            return AudioResult{cleanBuffers?reason:AudioStatus::invalidBuffers,slots,cleanBuffers};
        };
        if (!validId(id)) return blocked(AudioStatus::stale);
        auto before=pack(id,State::ready);
        if (!gate_.compare_exchange_strong(before,pack(id,State::inCallback),std::memory_order_acq_rel)) {
            return blocked(before==pack(id,State::inCallback)?AudioStatus::concurrent:
                           epoch(before)==id?AudioStatus::silent:AudioStatus::stale);
        }

        // Pinned until finish(). Control cannot retire or mutate active_ while
        // the word is InCallback/Revoking; no refcount or owning pointer on RT.
        auto& plan=*active_;
        const auto fail=[&](AudioStatus code,std::size_t slot=slots) noexcept {
            silence();
            lastFault_={code,slot,cleanBuffers};
            finish(id,false);
            return AudioResult{code,slot,cleanBuffers};
        };
        if (!cleanBuffers || output.left.size()!=plan.format.frames)
            return fail(AudioStatus::invalidBuffers);
        const auto sane=[](float x) noexcept { return std::isfinite(x) && std::abs(x)<=signalGuard; };
        auto left=std::span(plan.scratch[0]).first(plan.format.frames);
        auto right=std::span(plan.scratch[1]).first(plan.format.frames);
        for (std::size_t i=0;i<left.size();++i) {
            if (!sane(input.left[i]) || !sane(input.right[i])) return fail(AudioStatus::invalidInput);
            left[i]=input.left[i]; right[i]=input.right[i];
        }
        bool processed=false;
        for (std::size_t i=0;i<slots;++i) {
            if (!plan.instances[i] || plan.delay.slot[i].bypassed) continue;
            if (gate_.load(std::memory_order_acquire)!=pack(id,State::inCallback)) {
                silence(); finish(id,true); return {AudioStatus::silent,slots,true};
            }
            const auto reply=plan.instances[i]->render(left,right);
            if (!reply.accepted) return fail(AudioStatus::pluginFault,i);
            if (!reply.reportedLatency || *reply.reportedLatency!=plan.delay.slot[i].reported)
                return fail(AudioStatus::latencyChanged,i);
            if (!std::all_of(left.begin(),left.end(),sane) ||
                !std::all_of(right.begin(),right.end(),sane)) return fail(AudioStatus::invalidOutput,i);
            processed=true;
        }
        std::copy(left.begin(),left.end(),output.left.begin());
        std::copy(right.begin(),right.end(),output.right.begin());
        if (!finish(id,true)) return blocked(AudioStatus::silent);
        // Device adapter still rechecks its separate route epoch immediately
        // before sending frames. No transition smoothing or PDC is implemented.
        return {processed?AudioStatus::processed:AudioStatus::dry,slots,true};
    }

private:
    static_assert(std::atomic<Id>::is_always_lock_free);
    static constexpr unsigned shift=3;
    static constexpr Id stateMask=(Id{1}<<shift)-1;
    static constexpr Id maxEpoch=std::numeric_limits<Id>::max()>>shift;
    static_assert(static_cast<Id>(State::faulted)<=stateMask);
    static constexpr bool validId(Id id) noexcept { return id && id<=maxEpoch; }
    static constexpr Id pack(Id id,State state) noexcept { return (id<<shift)|static_cast<Id>(state); }
    static constexpr Id epoch(Id word) noexcept { return word>>shift; }
    static constexpr State phase(Id word) noexcept { return static_cast<State>(word&stateMask); }

    // The sole CAS failure possible for an acquired callback is Revoking;
    // no semantic observer can retire until this final release.
    bool finish(Id id,bool okay) noexcept {
        auto before=pack(id,State::inCallback);
        if (gate_.compare_exchange_strong(before,pack(id,okay?State::ready:State::faulted),
                                          std::memory_order_acq_rel)) return okay;
        if (before==pack(id,State::revoking))
            gate_.store(pack(id,okay?State::revoked:State::faulted),std::memory_order_release);
        return false;
    }

    Enablement mode_;
    std::unique_ptr<Plan> active_;
    std::atomic<Id> gate_{0};
    Id lastEpoch_{},lastGrant_{};
    AudioResult lastFault_{};
};
}
