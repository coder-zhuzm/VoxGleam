// SPDX-License-Identifier: MIT
#include "core/recording/windows_reviewed_pair_fixture_gate.hpp"
#include <cstdlib>
#include <functional>
#include <iostream>

namespace p=voxgleam::recording::windows_reviewed_pair_fixture_gate;
namespace in=p::in;
namespace h=p::h;
namespace rec=voxgleam::recording;
using in::Traffic;
namespace {
unsigned checks;
void check(bool yes,const char* why) {
    if(!yes) {std::cerr<<"FAIL "<<why<<'\n';std::exit(1);} ++checks;
}
constexpr h::Id view=71,reviewAction=400,record=402;
constexpr std::uint64_t first=(std::uint64_t{1}<<36)+517;
struct Policy final : h::PermissionSource {
    h::Access access=h::Access::allowed;
    h::Id revision=9;
    h::Evidence read(const h::Offer& o) noexcept override {
        return {o.nonce,o.input.catalog,o.input.incarnation,revision,access};
    }
};
struct Cookies final : h::CookieOwner {
    bool revoke(h::Cookie x) noexcept override {return x==38;}
};
struct Source final:p::SourceAuthority {
    Policy independent;
    std::shared_ptr<const p::ReviewedInput> exact;
    std::function<void()> onPermission;
    std::shared_ptr<const p::ReviewedInput> current() const noexcept override {return exact;}
    h::Evidence independentPermission(const h::Offer& offer) noexcept override {
        if(const auto action=std::exchange(onPermission,{})) action();
        return independent.read(offer);
    }
};
enum class Mode { ok, wrongPort, unknownDrain, folderBefore, folderWhileOpening, folderAfterDrain,
    sourceCopyAfterDrain, policyWhileChecking, explicitRelayAfterBorrow, explicitRelayBeforeCommit };
struct Trace {
    unsigned prepares{},starts{},borrowed{},released{},closed{},consumed{},writes{},published{},abandon{},veto{};
    std::uint64_t firstFrame{},frames{};
};
struct Sink final:rec::PrintedTakeSink {
    Trace& trace;
    std::function<void()> beforeCommit;
    explicit Sink(Trace& t,std::function<void()> f):trace(t),beforeCommit(std::move(f)){}
    bool appendPackedPairTrack(bool,std::span<const char>) noexcept override {++trace.writes;return true;}
    rec::TakeStatus publishPair(std::uint64_t) noexcept override {return rec::TakeStatus::publishFailed;}
    rec::TakeStatus publishPairAt(std::uint64_t start,std::uint64_t count) noexcept override {
        if(beforeCommit) beforeCommit();
        if(trace.veto) return rec::TakeStatus::publishFailed;
        ++trace.published;trace.firstFrame=start;trace.frames=count;
        return rec::TakeStatus::published;
    }
    void abandon() noexcept override {++trace.abandon;}
};
struct Folder final:p::Destination {
    Trace& trace;
    std::shared_ptr<const p::ChosenFolder> chosen;
    std::function<void()> during,beforeCommit;
    explicit Folder(Trace& x):trace(x){}
    bool current() const noexcept override {return true;} // current even after switching to another reviewed folder
    std::shared_ptr<const p::ChosenFolder> currentChoice() const noexcept override {return chosen;}
    void revokePublication() noexcept override {++trace.veto;}
    std::shared_ptr<rec::PrintedTakeSink> consume(unsigned rate) noexcept override {
        if(rate!=48000) return {};
        ++trace.consumed;
        if(during) during();
        return std::make_shared<Sink>(trace,beforeCommit);
    }
};
struct Fixture final {
    const in::act::InterfaceRow pick{L"sim-capture-only",in::act::Source::exactActiveCaptureInterface};
    in::act::InterfaceDirectory directory{std::span(&pick,1)};
    std::shared_ptr<Policy> policy=std::make_shared<Policy>();
    std::shared_ptr<h::Broker> broker=std::make_shared<h::Broker>(std::make_shared<Cookies>(),policy,true,h::ReviewMode::required);
    std::shared_ptr<Source> source=std::make_shared<Source>();
    Trace stats;
    std::shared_ptr<Folder> destination=std::make_shared<Folder>(stats);
    std::unique_ptr<p::Owner> owner;
    h::Id attempt{};

    Fixture() {
        const auto target=directory.choose(1);
        check(bool(target),"explicit synthetic DeviceInformation row");
        attempt=broker->begin(*target,{11,2,3,0,0,0},true);
        const auto offer=broker->claimActivation(attempt);
        check(bool(offer) && broker->maySubmit(attempt),"actual Broker issuance; fake policy and cookie");
        broker->completeActivation(attempt,38,broker->permission(*offer),h::Finish::unavailable);
        const auto forReview=broker->claimReview(attempt,{reviewAction,view,true});
        check(bool(forReview),"separate explicit review, actual retained Broker");
        const auto review=broker->completeReview(*forReview,h::ReviewFormat{48000,2,3});
        check(bool(review),"synthetic descriptor confirmed");
        const auto take=broker->claimReviewedStart(attempt,{record,view,true},reviewAction,1);
        check(bool(take),"separate Start confirms stereo channel 1 (not default)");
        auto lease=broker->completeStart(take->exact,true,true);
        check(bool(lease),"issued typed retained identity, mock cookie retirement");
        source->exact=std::make_shared<p::ReviewedInput>(p::ReviewedInput{
            broker,*offer,std::move(*lease),*review,{record,view,true},9});
        destination->chosen=std::make_shared<p::ChosenFolder>(p::ChosenFolder{
            view,51,401,14,26,{8,9,10},L"exact-take"});
        owner=p::Owner::bindFixture(source,source->exact,destination,destination->chosen);
        check(bool(owner) && stats.consumed==0 && stats.starts==0,"binding is passive");
    }
    ~Fixture() {
        broker->cancel(attempt);
        (void)broker->closedIssued(attempt,h::raw::Drain::closedAndDrained);
    }
    void replaceFolder() {
        auto newer=std::make_shared<p::ChosenFolder>(*destination->chosen);
        ++newer->epoch;
        ++newer->folderId[0];
        destination->chosen=std::move(newer);
    }
};

struct Port final:in::Port {
    Fixture& f;Mode mode;
    bool heldPacket{},keepDrain{};
    Port(Fixture& x,Mode m):in::Port(Synthetic::pathOnlyFixture),f(x),mode(m),keepDrain(m==Mode::unknownDrain){}
    in::AuthorizedIdentity identity() const noexcept override {
        const auto& chosen=f.source->exact->issued.sameOffer;
        return {mode==Mode::wrongPort?std::wstring_view(L"wanted-by-name-only"):chosen.target.pathForActivation(),
                chosen.nonce,chosen.input.catalog,chosen.input.incarnation,true,true};
    }
    h::Access permission() const noexcept override {return h::Access::allowed;}
    rec::wasapi_raw::NativeFormat inspect() noexcept override {return {48000,2,8,true};}
    Traffic prepare() noexcept override {++f.stats.prepares;return Traffic::ready;}
    Traffic start() noexcept override {++f.stats.starts;return Traffic::ready;}
    Traffic wait() noexcept override {return Traffic::ready;}
    Traffic packet(rec::wasapi_raw::PacketView& p) noexcept override {
        if(heldPacket) std::abort();
        heldPacket=true;
        const auto next=f.stats.borrowed++;
        static constexpr std::array<float,4> right{.125f,-.5f,.375f,.25f};
        p={std::as_bytes(std::span(right)),2,first+next*2,true,false,false};
        if(mode==Mode::explicitRelayAfterBorrow) f.owner->revoke();
        if(next==2) f.owner->stop();
        return Traffic::packet;
    }
    bool release() noexcept override {if(!heldPacket)return false;heldPacket=false;++f.stats.released;return true;}
    h::raw::Drain closeAndDrain() noexcept override {
        if(heldPacket) std::abort();
        ++f.stats.closed;
        if(mode==Mode::folderAfterDrain) f.replaceFolder();
        if(mode==Mode::sourceCopyAfterDrain) f.source->exact=std::make_shared<p::ReviewedInput>(*f.source->exact);
        return keepDrain?h::raw::Drain::unknown:h::raw::Drain::closedAndDrained;
    }
};
struct Printer final:p::pair::Printer {
    bool render(rec::wasapi_raw::SelectedBlock block,std::span<float> l,std::span<float> r) noexcept override {
        for(std::size_t i=0;i<block.mono.size();++i) {l[i]=block.mono[i];r[i]=-block.mono[i];}
        return true;
    }
};
}

int main() {
    for(auto mode:{Mode::ok,Mode::wrongPort,Mode::unknownDrain,Mode::folderBefore,Mode::folderWhileOpening,
                  Mode::folderAfterDrain,Mode::sourceCopyAfterDrain,Mode::policyWhileChecking,
                  Mode::explicitRelayAfterBorrow,Mode::explicitRelayBeforeCommit}) {
        Fixture f;
        Printer print;
        auto port=std::make_shared<Port>(f,mode);
        if(mode==Mode::folderBefore) f.replaceFolder();
        if(mode==Mode::explicitRelayBeforeCommit) f.destination->beforeCommit=[&]{f.owner->revoke();};
        if(mode==Mode::folderWhileOpening) f.destination->during=[&]{f.replaceFolder();};
        if(mode==Mode::policyWhileChecking) f.source->onPermission=[&]{++f.policy->revision;};
        if(mode==Mode::ok) {
            check(f.owner->runFixture(port,print,false).status==in::Status::missingStart &&
                  !f.stats.starts && !f.stats.consumed,"implicit Start or Review cannot start capture");
        }
        const auto actual=f.owner->runFixture(port,print,true);
        check(f.stats.borrowed==f.stats.released,"every synthetic packet released before processing/close");
        if(mode==Mode::ok) {
            check(actual.status==in::Status::saved && f.stats.published==1 && !f.stats.veto &&
                  f.stats.firstFrame==first && f.stats.frames==4,"exact first stamp/current combined proof saves once");
            check(f.owner->runFixture(port,print,true).status==in::Status::missingStart && f.stats.starts==1,
                  "no replay of same reviewed record gesture");
        } else {
            check(actual.status!=in::Status::saved && !f.stats.published,"mismatched scope cannot publish");
            if(mode==Mode::folderBefore || mode==Mode::folderWhileOpening || mode==Mode::wrongPort ||
               mode==Mode::policyWhileChecking) check(!f.stats.starts,"no capture start while exact guard failed");
            if(mode==Mode::folderBefore || mode==Mode::wrongPort || mode==Mode::policyWhileChecking)
                check(!f.stats.consumed,"no stale destination grant consumed");
            if(mode==Mode::unknownDrain) {
                check(actual.status==in::Status::quarantined && f.stats.abandon==1 &&
                      !f.owner->retryDiscardAfterDrain(),"unproved drain holds only old port, deletes staged pair");
                port->keepDrain=false;
                check(f.owner->retryDiscardAfterDrain() && !f.stats.published,
                      "later discard-only drain never resurrects pair");
            }
            if(mode==Mode::folderWhileOpening || mode==Mode::folderAfterDrain ||
               mode==Mode::sourceCopyAfterDrain || mode==Mode::explicitRelayAfterBorrow || mode==Mode::explicitRelayBeforeCommit) {
                check(f.stats.veto==1 && f.stats.consumed==1 && f.stats.abandon==1,
                      "single writer publication veto, staged pair abandoned exactly once");
            }
        }
    }
    Fixture f;
    auto wrong=std::make_shared<p::ChosenFolder>(*f.destination->chosen);
    wrong->explicitCreate=record;
    check(!p::Owner::bindFixture(f.source,f.source->exact,f.destination,wrong),
          "capture Start is not a separate create authorization");
    wrong->explicitCreate=401;wrong->leaf=L"..\\other";
    check(!p::Owner::bindFixture(f.source,f.source->exact,f.destination,wrong),"auth must name one exact new leaf");
    auto counterfeit=std::make_shared<p::ReviewedInput>(*f.source->exact);
    counterfeit->reviewed.retainedIdentity={};
    check(!p::Owner::bindFixture(f.source,counterfeit,f.destination,f.destination->chosen),
          "copied logical IDs cannot manufacture actual retained review attempt");
    std::cout<<"Windows exact reviewed pair handoff "<<checks<<" checks passed (synthetic only)\n";
}
