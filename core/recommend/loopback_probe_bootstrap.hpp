#pragma once
// Developer probe bootstrap policy. No native process descriptor, file path,
// argument list, environment block or launcher implementation lives here.
#include "core/recommend/loopback_private_pipe.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace voxgleam::recommend::loopback::rendezvous::bootstrap {

enum class Target { unsupported, windowsX64, macArm64 };
enum class Artifact { none, voxgleamPrivatePreviewProbeV1 };
enum class Enable { off, approvedDeveloperProbe };
enum class Phase { idle, verified, stopping, reaped, failed, detached };
enum class Drain { pending, reaped, unavailable };
using Digest=std::array<std::uint8_t,32>;
using Revision=std::array<std::uint8_t,20>;

inline constexpr std::uint32_t receiptVersion=1;
inline constexpr std::uint64_t maxChildImageBytes=16U*1024U*1024U;
inline constexpr auto probeRunLimit=std::chrono::seconds(15);
inline constexpr auto stopDrainLimit=std::chrono::seconds(2);

// Compile this from the explicitly reviewed first-party build receipt, not
// from runtime input or a self-asserted version resource on the binary.
struct BuildReceipt {
    std::uint32_t schema{};
    Artifact artifact{};
    Target target{};
    Revision source{};
    std::uint64_t exactBytes{};
    Digest sha256{};
};


namespace compiled {

template <std::size_t BytesCount>
consteval std::array<std::uint8_t,BytesCount> hex(const char (&text)[BytesCount*2+1]) {
    const auto nibble=[](char c) {
        if (c>='0' && c<='9') return static_cast<unsigned>(c-'0');
        if (c>='a' && c<='f') return static_cast<unsigned>(c-'a'+10);
        throw "noncanonical build receipt";
    };
    std::array<std::uint8_t,BytesCount> result{};
    if (text[BytesCount*2]!='\0') throw "build receipt literal must terminate";
    for (std::size_t i=0;i<BytesCount;++i)
        result[i]=static_cast<std::uint8_t>((nibble(text[i*2])<<4U)|nibble(text[i*2+1]));
    return result;
}

// A build integration supplies only an exact source commit, byte size and
// checksum from the reviewed file. No generated receipt exists by default.
consteval BuildReceipt fixedProbeReceipt(Target target,std::uint64_t size,
                                        const char (&source)[41],const char (&sha256)[65]) {
    if ((target!=Target::windowsX64 && target!=Target::macArm64) || !size || size>maxChildImageBytes)
        throw "unsupported fixed probe receipt";
    return {receiptVersion,Artifact::voxgleamPrivatePreviewProbeV1,target,
            hex<20>(source),size,hex<32>(sha256)};
}

} // namespace compiled

struct ObjectStamp {
    std::uint64_t issuer{},instance{};
    bool operator==(const ObjectStamp&) const = default;
};

struct RetainedImage {
    ObjectStamp object;         // Same immutable object must be measured and actually loaded.
    Artifact artifact{};
    Target target{};
    Revision source{};
    std::uint64_t measuredBytes{};
    Digest measuredSha256{};
    bool pinnedThroughExecution{};
    bool protectedLoaderLayout{};
};

enum class InheritedRole { none, solePrivateReader };

// Facts captured by a trusted native observer from the actual launch, never
// manufactured from a PID, path, self-report, receipt string or a pipe type.
struct LaunchFacts {
    ObjectStamp process;        // Retained process object + birth, not PID.
    ObjectStamp executedImage;
    std::uint64_t generation{},pipeInstance{},childInstance{};
    std::uint32_t inheritedCount{};
    InheritedRole role{};
    bool fromOriginalAnonymousPair{};
    bool unrelatedDescriptorsClosed{};
    bool provenNoOtherInheritor{}; // Includes concurrent launch window and no remaining copies.
    bool writerNeverInheritable{};
    bool bootstrapContextBound{}; // Exact context separate from the bearer frame.
    bool fixedImageAndInvocation{};
    bool sameScopeAsOwner{};
    bool processLive{};
    bool operator==(const LaunchFacts&) const = default;
};

struct LaunchPlan {
    std::uint64_t generation{};
    std::uint64_t expectedSessionGeneration{};
    Time confirmedAt{};
};

struct Started {
    ObjectStamp cleanupLease;  // Owner-held capability; never constructed from a supplied child PID.
    LaunchFacts facts;
};

struct DecisionContext {
    Enable mode{Enable::off};
    std::uint64_t generation{},expectedSessionGeneration{};
    Time confirmedAt{};
};

namespace detail {

inline bool known(Target target) noexcept { return target==Target::windowsX64 || target==Target::macArm64; }
inline bool present(ObjectStamp o) noexcept { return o.issuer!=0 && o.instance!=0; }

template <typename T>
inline bool nonzero(const T& bytes) noexcept {
    return std::any_of(bytes.begin(),bytes.end(),[](auto byte){return byte!=0;});
}
inline bool receiptReady(const BuildReceipt& r) noexcept {
    return r.schema==receiptVersion && r.artifact==Artifact::voxgleamPrivatePreviewProbeV1 &&
           known(r.target) && r.exactBytes>0 && r.exactBytes<=maxChildImageBytes &&
           nonzero(r.source) && nonzero(r.sha256);
}
inline bool approvedImage(const BuildReceipt& r,const RetainedImage& image) noexcept {
    return receiptReady(r) && present(image.object) && image.pinnedThroughExecution &&
           image.protectedLoaderLayout && image.artifact==r.artifact && image.target==r.target &&
           image.source==r.source && image.measuredBytes==r.exactBytes && image.measuredSha256==r.sha256;
}
inline bool exactLaunch(const LaunchFacts& f,const RetainedImage& image,
                        std::uint64_t generation) noexcept {
    return present(f.process) && f.executedImage==image.object && f.generation==generation &&
           f.pipeInstance!=0 && f.childInstance!=0 && f.inheritedCount==1 &&
           f.role==InheritedRole::solePrivateReader && f.fromOriginalAnonymousPair &&
           f.unrelatedDescriptorsClosed && f.provenNoOtherInheritor &&
           f.writerNeverInheritable && f.bootstrapContextBound &&
           f.fixedImageAndInvocation && f.sameScopeAsOwner && f.processLive;
}
template <typename Duration>
inline bool within(Time now,Time start,Duration duration) noexcept {
    return now>=start && now-start<duration;
}

} // namespace detail

class NativeProofSource {
public:
    virtual ~NativeProofSource()=default;
    // A conforming source must itself be installed/reviewed trusted code.
    // False on both current native targets until image pin and inheritance
    // race are actually proven. Developer fixtures may inject inert evidence.
    [[nodiscard]] virtual bool supportsFixedProbe(Target target) const noexcept=0;
    [[nodiscard]] virtual std::optional<RetainedImage> retainFixedProbe() noexcept=0;
    // No path, external args, env, user-selected image, or fallback parameters.
    // Returns a real owner-held cleanup lease even if later proof failed.
    // If there is no lease the driver must have disposed any partial launch.
    [[nodiscard]] virtual std::optional<Started> startFixedProbe(
        const RetainedImage& fixed,const LaunchPlan& plan) noexcept=0;
    [[nodiscard]] virtual std::optional<LaunchFacts> observeExact(ObjectStamp cleanupLease) const noexcept=0;
    // Only the original anonymous writer from that lease; synchronous bounded
    // single write/close. Must not retain bytes, log, queue or retry.
    [[nodiscard]] virtual std::size_t writeOriginalOnce(ObjectStamp cleanupLease,Bytes bytes) noexcept=0;
    [[nodiscard]] virtual bool closeOriginalWriter(ObjectStamp cleanupLease) noexcept=0;
    virtual void stopExact(ObjectStamp cleanupLease) noexcept=0; // One nonblocking scoped stop request.
    [[nodiscard]] virtual Drain drainOne(ObjectStamp cleanupLease) noexcept=0;
    // Retire the capability under driver-owned cleanup; not a claim of exit.
    virtual void detachForReaping(ObjectStamp cleanupLease,ObjectStamp retainedImage) noexcept=0;
    virtual void releaseImage(ObjectStamp retained) noexcept=0;
};

// Explicitly unavailable on unproved platforms. No effectful launch path in
// this patch, even when a caller guesses a receipt, phase or opt-in flag.
class DisabledPlatform final : public NativeProofSource {
public:
    bool supportsFixedProbe(Target) const noexcept override { return false; }
    std::optional<RetainedImage> retainFixedProbe() noexcept override { return {}; }
    std::optional<Started> startFixedProbe(const RetainedImage&,const LaunchPlan&) noexcept override { return {}; }
    std::optional<LaunchFacts> observeExact(ObjectStamp) const noexcept override { return {}; }
    std::size_t writeOriginalOnce(ObjectStamp,Bytes) noexcept override { return 0; }
    bool closeOriginalWriter(ObjectStamp) noexcept override { return false; }
    void stopExact(ObjectStamp) noexcept override {}
    Drain drainOne(ObjectStamp) noexcept override { return Drain::unavailable; }
    void detachForReaping(ObjectStamp,ObjectStamp) noexcept override {}
    void releaseImage(ObjectStamp) noexcept override {}
};

// Supplies Wave4's LaunchSupervisor + ParentWriter only from checked facts.
// Trusted native callbacks do not re-enter; instance/driver outlive Wave4.
class VerifiedLauncher final : public LaunchSupervisor,public ParentWriter {
public:
    VerifiedLauncher(BuildReceipt expected,NativeProofSource& platform,Clock clock) noexcept :
        expected_(expected),platform_(platform),clock_(clock) {}
    VerifiedLauncher(const VerifiedLauncher&)=delete;
    VerifiedLauncher& operator=(const VerifiedLauncher&)=delete;

    ~VerifiedLauncher() override {
        stop();
        if (run_) detachUnconfirmed();
        releaseImage();
    }

    [[nodiscard]] std::optional<LaunchApproval> begin(const DecisionContext& ask) noexcept {
        if (phase_!=Phase::idle || ask.mode!=Enable::approvedDeveloperProbe || !clock_ ||
            !ask.generation || ask.expectedSessionGeneration!=1 ||
            !detail::within(clock_(),ask.confirmedAt,probeRunLimit) ||
            !detail::receiptReady(expected_) || !platform_.supportsFixedProbe(expected_.target)) return {};
        // The isolated probe gets a fresh Wave4 owner, whose first generation
        // alone is allowed. A failed attempt must not be reused under another ID.
        phase_=Phase::failed;
        ask_=ask;
        image_=platform_.retainFixedProbe();
        if (!image_ || !detail::approvedImage(expected_,*image_)) { releaseImage(); return {}; }
        if (!detail::within(clock_(),ask.confirmedAt,probeRunLimit)) { releaseImage(); return {}; }
        run_=platform_.startFixedProbe(*image_,{ask.generation,ask.expectedSessionGeneration,ask.confirmedAt});
        if (!run_ || !detail::present(run_->cleanupLease)) {
            run_.reset();
            releaseImage();
            return {}; // Missing lease is a platform takeback/cleanup failure, never permission.
        }
        writerHeld_=true;
        if (!detail::exactLaunch(run_->facts,*image_,ask.generation) || !liveFacts()) {
            stop();
            return {};
        }
        identity_=LaunchIdentity{ask.generation,run_->facts.childInstance,run_->facts.pipeInstance};
        phase_=Phase::verified;
        return LaunchApproval{Decision::approvedOneFirstPartyLaunch,*identity_,
                              ask.expectedSessionGeneration,ask.confirmedAt};
    }

    [[nodiscard]] bool sameLiveApprovedInstance(LaunchIdentity identity) const noexcept override {
        return phase_==Phase::verified && identity_ && *identity_==identity && liveFacts();
    }
    [[nodiscard]] PipeWitness witness() const noexcept override {
        if (!writerHeld_ || !identity_ || !sameLiveApprovedInstance(*identity_)) return {};
        return {*identity_,true,true,true}; // Derived only after complete evidence comparison.
    }
    [[nodiscard]] std::size_t tryWriteOnce(Bytes bytes) noexcept override {
        if (writeAttempted_ || !writerHeld_ || !identity_ || bytes.size()!=packetBytes ||
            !sameLiveApprovedInstance(*identity_)) return 0;
        const LaunchApproval expected{Decision::approvedOneFirstPartyLaunch,*identity_,
                                      ask_.expectedSessionGeneration,ask_.confirmedAt};
        const std::span<const std::uint8_t,packetBytes> frame(bytes.data(),packetBytes);
        if (!voxgleam::recommend::loopback::rendezvous::detail::decode(frame,expected)) return 0;
        writeAttempted_=true;
        return platform_.writeOriginalOnce(run_->cleanupLease,bytes);
    }
    [[nodiscard]] bool closeOwnedOnce() noexcept override {
        if (!writerHeld_ || !run_) return false;
        writerHeld_=false;
        const bool ok=platform_.closeOriginalWriter(run_->cleanupLease);
        if (!ok) stop(); // No second close attempt; revoke liveness first.
        return ok;
    }

    // Call after stopping Wave4 (revoke any preview grant), and from expiry,
    // replacement or failed-handoff paths. Has no waits or retry loops.
    void stop() noexcept {
        if (!run_ || phase_==Phase::stopping) return;
        phase_=Phase::stopping;
        identity_.reset();
        if (writerHeld_) {
            writerHeld_=false;
            (void)platform_.closeOriginalWriter(run_->cleanupLease);
        }
        stoppedAt_=clock_();
        platform_.stopExact(run_->cleanupLease);
    }

    void tick() noexcept {
        if (phase_==Phase::verified && !liveFacts()) stop();
        if (phase_!=Phase::stopping) return;
        const auto state=platform_.drainOne(run_->cleanupLease);
        if (state==Drain::reaped) {
            run_.reset();
            releaseImage();
            phase_=Phase::reaped;
        } else if (state==Drain::unavailable || !detail::within(clock_(),stoppedAt_,stopDrainLimit)) {
            detachUnconfirmed();
        }
    }
    [[nodiscard]] Phase phase() const noexcept { return phase_; }

private:
    [[nodiscard]] bool liveFacts() const noexcept {
        if (!run_ || !image_ || !clock_ || !detail::within(clock_(),ask_.confirmedAt,probeRunLimit)) return false;
        const auto latest=platform_.observeExact(run_->cleanupLease);
        return latest && *latest==run_->facts && detail::exactLaunch(*latest,*image_,ask_.generation);
    }
    void detachUnconfirmed() noexcept {
        platform_.detachForReaping(run_->cleanupLease,image_?image_->object:ObjectStamp{});
        run_.reset();
        image_.reset(); // Retained lock transfers with the still-outstanding cleanup lease.
        phase_=Phase::detached; // Not confirmed reaped.
    }
    void releaseImage() noexcept {
        if (!image_) return;
        const auto object=image_->object;
        image_.reset();
        if (detail::present(object)) platform_.releaseImage(object);
    }

    const BuildReceipt expected_;
    NativeProofSource& platform_;
    Clock clock_{};
    DecisionContext ask_{};
    std::optional<RetainedImage> image_;
    std::optional<Started> run_;
    std::optional<LaunchIdentity> identity_;
    Time stoppedAt_{};
    Phase phase_{Phase::idle};
    bool writerHeld_{},writeAttempted_{};
};

// The only compose-and-start path: Wave4 receives the VerifiedLauncher as
// its supervisor AND sole writer. No synthetic witness slots exposed here.
class DedicatedProbeSession final {
public:
    DedicatedProbeSession(BuildReceipt receipt,NativeProofSource& platform,Clock clock,
                          LocalTransport& transport,Entropy entropy) noexcept :
        launcher_(receipt,platform,clock),clock_(clock),transport_(transport),entropy_(entropy) {}
    DedicatedProbeSession(const DedicatedProbeSession&)=delete;
    DedicatedProbeSession& operator=(const DedicatedProbeSession&)=delete;
    ~DedicatedProbeSession() { stop(); }

    [[nodiscard]] std::optional<SessionTicket> start(const DecisionContext& ask) noexcept {
        if (gate_) return {};
        const auto approval=launcher_.begin(ask);
        if (!approval) return {};
        gate_.emplace(*approval,launcher_,clock_,transport_,entropy_);
        if (gate_->arm(launcher_)) {
            ticket_=gate_->start();
            if (ticket_) return ticket_;
        }
        stop();
        return {};
    }

    // Native accept/read/flush may use this exact owner only during the
    // same serialized step. Do not retain it for an asynchronous callback.
    [[nodiscard]] SessionOwner* beforeIo(SessionTicket event) noexcept {
        if (!gate_ || !ticket_ || *ticket_!=event) return nullptr;
        launcher_.tick();
        if (!gate_->beforeIo(event)) { stop(); return nullptr; }
        return &gate_->transportOwner();
    }
    void tick() noexcept {
        if (ticket_) (void)beforeIo(*ticket_); // Tests launch identity even when no I/O is pending.
        else launcher_.tick();                // Only drives a pending stop/drain.
    }
    void stop() noexcept {
        ticket_.reset();
        if (gate_) { gate_->stop(); gate_.reset(); }
        launcher_.stop();
    }

    [[nodiscard]] Phase phase() const noexcept { return launcher_.phase(); }

private:
    VerifiedLauncher launcher_;
    Clock clock_{};
    LocalTransport& transport_;
    Entropy entropy_{};
    std::optional<DedicatedPreviewOwner> gate_;
    std::optional<SessionTicket> ticket_;
};

} // namespace voxgleam::recommend::loopback::rendezvous::bootstrap
