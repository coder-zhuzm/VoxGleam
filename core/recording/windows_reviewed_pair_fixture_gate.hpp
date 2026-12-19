// SPDX-License-Identifier: MIT
#pragma once
#include "core/recording/windows_input_handoff.hpp"
#include "core/recording/windows_pair_session.hpp"

namespace voxgleam::recording::windows_reviewed_pair_fixture_gate {
namespace h=windows_input_handoff;
namespace in=windows_input_transport;
namespace pair=windows_pair_session;

// Device-free composition only. The native Worker/permission issuer remains
// the source of the retained review/activation lease; this cannot issue one.
struct ReviewedInput {
    std::shared_ptr<h::Broker> exactIssuer;
    h::Offer reviewed;
    h::Lease issued;
    h::FormatReview reviewedFormat;
    h::ReviewAction record;
    h::Id policy{};
};
class SourceAuthority {
public:
    virtual ~SourceAuthority()=default;
    // Retain the original observed exact selection identity; a copy or a new
    // current selection cannot repair a retired view. No activation here.
    virtual std::shared_ptr<const ReviewedInput> current() const noexcept=0;
    virtual h::Evidence independentPermission(const h::Offer&) noexcept=0;
};
struct ChosenFolder {
    h::Id view{},chooser{},explicitCreate{},epoch{};
    std::uint64_t volume{};
    std::array<std::uint8_t,16> folderId{};
    std::wstring leaf;
};
class Destination : public pair::Destination {
public:
    // Exact current pinned selection and separate creation action; not
    // derived from a path, matching name, or earlier read-only ACL review.
    virtual std::shared_ptr<const ChosenFolder> currentChoice() const noexcept=0;
    // Thread-safe monotonic publication veto. A future NTFS adapter must
    // relay directly to its exact writer lease (never a new folder).
    virtual void revokePublication() noexcept=0;
};

class Owner final {
public:
    Owner(const Owner&)=delete;
    Owner& operator=(const Owner&)=delete;

    [[nodiscard]] static std::unique_ptr<Owner> bindFixture(
        std::shared_ptr<SourceAuthority> source,std::shared_ptr<const ReviewedInput> exactInput,
        std::shared_ptr<Destination> destination,std::shared_ptr<const ChosenFolder> exactFolder) noexcept try {
        if(!source || !destination || !exactInput || !exactFolder ||
           !matches(*exactInput,*exactFolder)) return {};
        // Deliberately no IO or permission query while creating a candidate.
        return std::unique_ptr<Owner>(new Owner(std::move(source),std::move(exactInput),
                                               std::move(destination),std::move(exactFolder)));
    } catch(...) {return {};}

    void stop() noexcept {control_.stop();}
    void revoke() noexcept {
        control_.revoke();
        if(!signaled_.exchange(true)) destination_->revokePublication();
    }
    [[nodiscard]] bool retryDiscardAfterDrain() noexcept {return worker_.retryDiscardAfterDrain();}

    [[nodiscard]] pair::Result runFixture(const std::shared_ptr<in::Port>& port,
                                          pair::Printer& print,bool explicitPress) noexcept try {
        if(!port || !port->pathOnlyFixture()) return {in::Status::blocked};
        if(!explicitPress) return {in::Status::missingStart};
        if(!current()) return {in::Status::stale};
        const auto& bound=input_->issued.sameOffer;
        // Never use a persisted path or unreviewed destination text here.
        const in::Start exact{bound.target,bound.input,{},bound.nonce,true};
        GuardFolder folder(*this);
        return worker_.runFixture(exact,control_,port,folder,print);
    } catch(...) {
        revoke();return {in::Status::driverFailure};
    }
private:
    Owner(std::shared_ptr<SourceAuthority> s,std::shared_ptr<const ReviewedInput> input,
          std::shared_ptr<Destination> d,std::shared_ptr<const ChosenFolder> folder) noexcept
        :source_(std::move(s)),input_(std::move(input)),destination_(std::move(d)),folder_(std::move(folder)){}

    [[nodiscard]] static bool matches(const ReviewedInput& input,const ChosenFolder& folder) noexcept {
        const auto& old=input.reviewed;
        const auto& bound=input.issued.sameOffer;
        const auto& format=input.reviewedFormat;
        return input.exactIssuer && old.nonce && bound.nonce==old.nonce && input.policy &&
               input.issued.currentAccess && old.retainedIdentity.same(bound.retainedIdentity) &&
               old.target.active() && bound.target.active() &&
               bound.target.pathForActivation()==old.target.pathForActivation() &&
               old.input.input && bound.input.input==old.input.input && bound.input.catalog==old.input.catalog &&
               bound.input.incarnation==old.input.incarnation && format.format.valid() &&
               bound.input.rate==format.format.rate && bound.input.channels==format.format.channels &&
               bound.input.monoChannel<bound.input.channels &&
               format.view && format.gesture && input.record.explicitPress &&
               input.record.view==format.view && input.record.gesture>format.gesture &&
               folder.view==format.view && folder.chooser && folder.epoch && folder.explicitCreate &&
               folder.explicitCreate!=format.gesture && folder.explicitCreate!=input.record.gesture &&
               folder.volume && std::ranges::any_of(folder.folderId,[](auto b){return b!=0;}) &&
               !folder.leaf.empty() && folder.leaf.size()<=64 &&
               folder.leaf.front()!=L'.' && folder.leaf.front()!=L' ' &&
               folder.leaf.back()!=L'.' && folder.leaf.back()!=L' ' &&
               std::ranges::none_of(folder.leaf,[](wchar_t ch){return ch<32 ||
                   std::wstring_view(L"<>:\"/\\|?*").find(ch)!=std::wstring_view::npos;});
    }

    [[nodiscard]] bool cheap() const noexcept {
        return !control_.revoked() && input_->reviewed.target.active() &&
               input_->issued.sameOffer.target.active() && input_->issued.currentAccess->load()==h::Access::allowed &&
               input_->exactIssuer->phase()==h::Phase::issued && source_->current()==input_ &&
               destination_->currentChoice()==folder_ && destination_->current();
    }
    [[nodiscard]] bool current() noexcept {
        const auto stop=[&]{revoke();return false;};
        if(!cheap()) return stop();
        const auto& exact=input_->issued.sameOffer;
        const auto external=source_->independentPermission(exact);
        const auto issuer=input_->exactIssuer->permission(exact);
        if(external.policyRevision!=input_->policy || issuer.policyRevision!=input_->policy ||
           !h::verifies(exact,external) || !h::verifies(exact,issuer) || !cheap()) return stop();
        return true;
    }

    class GuardSink final : public PrintedTakeSink {
    public:
        GuardSink(Owner& owner,std::shared_ptr<PrintedTakeSink> downstream) noexcept
            :owner_(owner),downstream_(std::move(downstream)){}
        bool appendPackedPairTrack(bool wet,std::span<const char> b) noexcept override {
            return downstream_ && owner_.current() && downstream_->appendPackedPairTrack(wet,b) && owner_.current();
        }
        TakeStatus publishPair(std::uint64_t frames) noexcept override {
            return downstream_ && owner_.current()?downstream_->publishPair(frames):TakeStatus::publishFailed;
        }
        TakeStatus publishPairAt(std::uint64_t firstFrame,std::uint64_t frames) noexcept override {
            return downstream_ && owner_.current()?downstream_->publishPairAt(firstFrame,frames):TakeStatus::publishFailed;
        }
        void abandon() noexcept override {
            if(auto owned=std::exchange(downstream_,{})) owned->abandon();
        }
    private:
        Owner& owner_;
        std::shared_ptr<PrintedTakeSink> downstream_;
    };
    class GuardFolder final : public pair::Destination {
    public:
        explicit GuardFolder(Owner& owner) noexcept:owner_(owner){}
        bool current() const noexcept override {return owner_.current();}
        std::shared_ptr<PrintedTakeSink> consume(unsigned rate) noexcept override {
            if(!current()) return {};
            auto next=owner_.destination_->consume(rate); // exact already-reviewed folder authority
            if(!next) return {};
            if(current()) {
                try {return std::make_shared<GuardSink>(owner_,next);}
                catch(...) {owner_.revoke();}
            }
            next->abandon();return {};
        }
    private:
        Owner& owner_;
    };

    std::shared_ptr<SourceAuthority> source_;
    std::shared_ptr<const ReviewedInput> input_;
    std::shared_ptr<Destination> destination_;
    std::shared_ptr<const ChosenFolder> folder_;
    in::Control control_;
    std::atomic_bool signaled_{};
    pair::Owner worker_{true}; // only its synthetic-only runFixture is exposed
};
} // namespace voxgleam::recording::windows_reviewed_pair_fixture_gate
