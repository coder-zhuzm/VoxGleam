#pragma once
// Fixed first-party developer probe body. Native boot stays unsupported until
// a trusted immutable launch/context adapter exists; no secret or network I/O.
#include "core/recommend/loopback_probe_bootstrap.hpp"

#include <chrono>
#include <optional>

namespace voxgleam::recommend::loopback::rendezvous::bootstrap {

struct ChildContext {
    LaunchPlan independentlyBoundPlan;
    RetainedImage independentlyMeasuredImage;
    LaunchFacts retainedFacts;
};

enum class ProbeResult { waiting, acceptedNoUse, denied, unsupported };

class FixedProbeChild final : private FirstPartyPreviewClient {
public:
    FixedProbeChild(BuildReceipt expected,Clock clock) noexcept : expected_(expected),clock_(clock) {}
    FixedProbeChild(const FixedProbeChild&)=delete;
    FixedProbeChild& operator=(const FixedProbeChild&)=delete;

    [[nodiscard]] bool bind(const ChildContext& context,ChildReader& originalReader) noexcept {
        if (attempted_ || !clock_) return false;
        attempted_=true;
        const auto& plan=context.independentlyBoundPlan;
        const auto& image=context.independentlyMeasuredImage;
        const auto& facts=context.retainedFacts;
        if (!plan.generation || plan.expectedSessionGeneration!=1 ||
            !detail::within(clock_(),plan.confirmedAt,probeRunLimit) ||
            !detail::approvedImage(expected_,image) || !detail::exactLaunch(facts,image,plan.generation)) {
            result_=ProbeResult::denied;
            return false; // Unadopted reader is still owned by its adapter.
        }
        deadlineBase_=plan.confirmedAt;
        const LaunchApproval bound{Decision::approvedOneFirstPartyLaunch,
            {plan.generation,facts.childInstance,facts.pipeInstance},1,plan.confirmedAt};
        receiver_.emplace(bound,static_cast<FirstPartyPreviewClient&>(*this),clock_);
        if (!receiver_->arm(originalReader)) { receiver_.reset(); result_=ProbeResult::denied; return false; }
        return true;
    }

    [[nodiscard]] ProbeResult receive(Bytes bytes,End state) noexcept {
        if (!receiver_ || result_!=ProbeResult::waiting || checked_) return result_;
        if (!detail::within(clock_(),deadlineBase_,probeRunLimit)) {
            receiver_->cancel();
            result_=ProbeResult::denied;
            return result_;
        }
        switch (receiver_->feed(bytes,state)) {
            case Intake::admitted:
                verifiedAt_=clock_();
                checked_=true;
                break;
            case Intake::rejected:
                result_=ProbeResult::denied;
                break;
            default: break;
        }
        return result_;
    }

    // A short bounded post-EOF observation window lets the parent observe the
    // exact live child after closing its writer. No sleep, network, or output.
    [[nodiscard]] ProbeResult tick() noexcept {
        constexpr auto observation=std::chrono::milliseconds(500);
        if (!receiver_ || result_!=ProbeResult::waiting) return result_;
        const auto now=clock_();
        if (!detail::within(now,deadlineBase_,probeRunLimit)) {
            receiver_->cancel();
            result_=ProbeResult::denied;
        } else if (checked_ && now>=verifiedAt_ && now-verifiedAt_>=observation) {
            receiver_->cancel();
            result_=ProbeResult::acceptedNoUse;
        }
        return result_;
    }

private:
    [[nodiscard]] bool acceptPrivatePreview(PreviewEndpoint endpoint,KeyView token) noexcept override {
        // No bearer, endpoint, source text or user data retained. This probe
        // merely verifies that the one private handoff reached the correct child.
        return endpoint.ipv4LoopbackPort!=0 && endpoint.sessionGeneration==1 &&
               voxgleam::recommend::loopback::detail::sessionHasKey(token);
    }
    void discardPrivatePreview() noexcept override {} // Nothing was retained by the probe.

    const BuildReceipt expected_;
    Clock clock_{};
    std::optional<PrivatePipeClient> receiver_;
    Time deadlineBase_{},verifiedAt_{};
    ProbeResult result_{ProbeResult::waiting};
    bool attempted_{},checked_{};
};

} // namespace voxgleam::recommend::loopback::rendezvous::bootstrap
