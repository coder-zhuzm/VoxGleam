#pragma once
#include "apps/desktop/transient_analysis_panel.hpp"
#include "core/recording/mac_capture_bridge.hpp"
#include "core/recording/sealed_raw_snapshot.hpp"

namespace desktop::mac_capture_app {
namespace transient=desktop::transient_analysis;
namespace sealed=voxgleam::recording::completed_raw_handoff;

// One provider for this workspace lifetime. Current/mount/retire/request are
// serialized on JUCE's message thread. Worker sees only the retained evidence,
// immutable generations and stop token, never the Bridge or UI.
class CaptureSnapshotProvider final : public transient::Provider,
    public std::enable_shared_from_this<CaptureSnapshotProvider> {
    using Bridge=voxgleam::recording::mac_capture::Bridge;
public:
    CaptureSnapshotProvider(std::shared_ptr<Bridge> bridge,std::function<bool()> enabled)
        : bridge_(std::move(bridge)),enabled_(std::move(enabled)) {}
    ~CaptureSnapshotProvider() override { retire(); }

    bool enter(transient::Ticket ticket) {
        if(ticket_ || busy_ || !ticket.valid() || !eligible() ||
           !bridge_->savedIdentityAvailable(ticket.capture)) return false;
        ticket_=ticket;
        return true;
    }
    void retire() noexcept {
        abort_.request_stop();
        ticket_.reset();
        claimed_=false;
    }
    [[nodiscard]] std::optional<transient::Ticket> current() const noexcept override try {
        if(!ticket_ || !eligible()) return {};
        const auto version=ticket_->capture;
        return (claimed_ ? bridge_->savedIdentityCurrent(version) : bridge_->savedIdentityAvailable(version))
            ? ticket_ : std::optional<transient::Ticket>{};
    } catch(...) { return {}; }

    void request(transient::Ticket ticket,std::stop_token uiStop,Completion done) override {
        if(!done) return;
        if(uiStop.stop_requested() || busy_ || current()!=ticket) { done(ticket,{}); return; }
        if(claimed_) { retire(); done(ticket,{}); return; }
        auto receipt=bridge_->takeSavedIdentity(ticket.capture,true);
        if(!receipt || !receipt->identity) { done(ticket,{}); return; }
        if(worker_.joinable()) worker_.join();
        abort_=std::stop_source{};
        const auto stop=abort_;
        const auto weak=weak_from_this();
        claimed_=busy_=true;
        try {
            worker_=std::jthread([weak,ticket,uiStop,stop,receipt=std::move(*receipt),done]() mutable {
                std::stop_callback relay(uiStop,[stop]() mutable { stop.request_stop(); });
                const auto token=stop.get_token();
                auto owner=read(ticket,receipt,token);
                juce::MessageManager::callAsync([weak,ticket,uiStop,token,owner=std::move(owner),done]() mutable {
                    const auto self=weak.lock();
                    if(!self) return;
                    self->busy_=false;
                    if(uiStop.stop_requested() || token.stop_requested() || self->current()!=ticket || !owner) {
                        self->retire();
                        done(ticket,{});
                        return;
                    }
                    done(ticket,std::move(owner));
                });
            });
        } catch(...) {
            busy_=false;
            retire();
            done(ticket,{});
        }
    }

private:
    [[nodiscard]] bool eligible() const noexcept try {return enabled_ && enabled_();} catch(...) {return false;}

    [[nodiscard]] static transient::Snapshot::Owner read(
            transient::Ticket ticket,const voxgleam::recording::mac_capture::Backend::Result& receipt,
            std::stop_token stop) noexcept try {
        if(stop.stop_requested() || !receipt.identity) return {};
        const auto& exact=*receipt.identity;
        const sealed::Scope scope{ticket.analysisContext,receipt.intent,receipt.take.lease,ticket.capture};
        auto seal=sealed::Seal::pin(scope,voxgleam::recording::raw_input::Drain::closedAndDrained,
            receipt.take,exact.rate,exact.pcmSha,exact.directory.get(),exact.readonly.get());
        if(!seal) return {};
        auto bytes=seal->snapshot(true,[&]{ return sealed::Current{scope,true,!stop.stop_requested()};},stop);
        if(!bytes) return {};
        const auto span=bytes->wavBytes();
        transient::Snapshot::Builder builder(span.size(),stop);
        builder.append({reinterpret_cast<const unsigned char*>(span.data()),span.size()},stop);
        return std::move(builder).seal(stop);
    } catch(...) { return {}; }

    const std::shared_ptr<Bridge> bridge_;
    const std::function<bool()> enabled_;
    std::optional<transient::Ticket> ticket_;
    bool busy_{},claimed_{};
    std::stop_source abort_;
    std::jthread worker_;
};
}
