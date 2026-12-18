// Existing exact selector + D4 review broker + actual mono RAW writer.
// The owner and capture source below are deterministic software fixtures.
#include "core/recording/windows_capture_bridge.hpp"
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>

namespace w=voxgleam::recording::windows_capture;
namespace h=w::ho;
namespace t=w::in;
using w::Id;
constexpr h::ReviewFormat stereo{48000,2,3};
void check(bool success,const char* what){if(!success) throw std::runtime_error(what);}
struct Temp {
    w::fs::path p=w::fs::canonical(w::fs::temp_directory_path())/("vg-review-bridge-"+std::to_string(std::random_device{}()));
    Temp(){check(w::fs::create_directory(p),"private temp");}
    ~Temp(){std::error_code e; w::fs::remove_all(p,e);}
};
struct Grant final : h::PermissionSource {
    std::atomic<h::Access> access{h::Access::allowed};
    std::atomic<Id> revision{1};
    h::Evidence read(const h::Offer& o) noexcept override {
        return {o.nonce,o.input.catalog,o.input.incarnation,revision.load(),access.load()};
    }
};
struct Cookies final : h::CookieOwner {
    bool revoke(h::Cookie value) noexcept override {return value==27;}
};
struct Exclusive final : w::Bridge::TransportLease {
    bool current() const noexcept override {return true;} // synthetic only
};
struct State {
    std::atomic<unsigned> ports{},reviews{},readmitted{},prepared{},started{},released{},packets{};
    std::atomic_bool readBarrier{},reading{},lateMask{},finalMask{},staleOnPrepare{},unbound{};
};
struct Sent final : t::Port {
    State& state;
    h::Offer offer;
    std::atomic<h::Access>& access;
    std::array<float,4> data{.25f,.5f,.125f,-.5f};
    bool inspected{},borrowed{};
    unsigned consumed{};
    Sent(State& s,h::Lease lease)
        :Port(Synthetic::pathOnlyFixture),state(s),offer(std::move(lease.sameOffer)),access(*lease.currentAccess) {++state.ports;}
    t::AuthorizedIdentity identity() const noexcept override {
        return {offer.target.pathForActivation(),offer.nonce,offer.input.catalog,offer.input.incarnation,true,true};
    }
    h::Access permission() const noexcept override {return access.load();}
    t::wf::NativeFormat inspect() noexcept override {inspected=true; return {48000,2,8,true};}
    t::Traffic prepare() noexcept override {++state.prepared;return t::Traffic::ready;}
    t::Traffic start() noexcept override {++state.started;return t::Traffic::ready;}
    t::Traffic wait() noexcept override {
        if(consumed>=state.packets) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return consumed<state.packets?t::Traffic::ready:t::Traffic::idle;
    }
    t::Traffic packet(t::wf::PacketView& output) noexcept override {
        if(consumed>=state.packets) return t::Traffic::idle;
        if(borrowed) return t::Traffic::faulty;
        borrowed=true;
        output={std::as_bytes(std::span(data)),2,100+std::uint64_t(consumed)*2,true,false,false};
        ++consumed; return t::Traffic::packet;
    }
    bool release() noexcept override {
        if(!borrowed) return false;
        borrowed=false;++state.released;return true;
    }
    t::raw::Drain closeAndDrain() noexcept override {
        return !borrowed?t::raw::Drain::closedAndDrained:t::raw::Drain::unknown;
    }
};
struct SDK final : w::Backend {
    State state;
    unsigned legacyShapeCalls{},legacyTakes{};
    w::sel::Read read(const w::sel::Refresh& ticket) override {
        if(!ticket.claim()) return {};
        return {w::sel::Status::listed,{{L"first-exact-interface",L"Microphone",true,true},
                                          {L"second-exact-interface",L"Microphone",true,true}},0};
    }
    t::wf::NativeFormat shape(const t::act::Target&) noexcept override {++legacyShapeCalls; return {};}
    bool request(const std::shared_ptr<h::Broker>& broker,Id nonce) noexcept override try {
        const auto offer=broker->claimActivation(nonce);
        if(!offer || offer->input.rate || offer->input.channels ||
           offer->target.pathForActivation()!=L"second-exact-interface") return false;
        broker->completeActivation(nonce,27,broker->permission(*offer),h::Finish::unavailable);
        return true;
    } catch(...) {return false;}
    struct Owner final : Worker {
        SDK& sdk;
        const std::thread::id owner=std::this_thread::get_id();
        bool measured{};
        unsigned checks{};
        explicit Owner(SDK& driver):sdk(driver){}
        std::optional<Delivered> take(const std::shared_ptr<h::Broker>&,Id) noexcept override {
            ++sdk.legacyTakes; return {};
        }
        std::optional<h::FormatReview> review(const std::shared_ptr<h::Broker>& b,Id nonce,
                                             h::ReviewAction press) noexcept override try {
            const auto loan=b->claimReview(nonce,press);
            if(!loan) return {};
            ++sdk.state.reviews;
            sdk.state.reading=true;
            while(sdk.state.readBarrier) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            const auto r=b->completeReview(*loan,stereo);
            measured=bool(r);
            sdk.state.reading=false;
            return r;
        } catch(...) {return {};}
        std::optional<Delivered> takeReviewed(const std::shared_ptr<h::Broker>& b,Id nonce,
                           h::ReviewAction p,Id ticket,unsigned ch) noexcept override try {
            if(owner!=std::this_thread::get_id() || !measured) return {};
            const auto r=b->claimReviewedStart(nonce,p,ticket,ch);
            if(!r) return {};
            ++sdk.state.readmitted;
            const auto changed=h::ReviewFormat{48000,2,9};
            const auto actual=sdk.state.finalMask?changed:stereo;
            const auto retired=const_cast<h::CookieOwner*>(b->cookieOwner())->revoke(r->exact.exactCookie);
            auto delivered=b->completeStart(r->exact,actual==r->expected,retired);
            if(!delivered) { (void)b->rejectedStartReturned(r->exact); return {}; }
            return Delivered{*delivered,std::make_unique<Sent>(sdk.state,*delivered)};
        } catch(...) {return {};}
        bool bindReviewedMix(t::Port& p,const h::ReviewFormat& format,const h::Lease& lease,
                             const t::Control& ctl) noexcept override {
            auto* const actual=dynamic_cast<Sent*>(&p);
            return !sdk.state.unbound && owner==std::this_thread::get_id() && actual && !actual->inspected && !ctl.revoked() &&
                format==stereo && lease.sameOffer.input.rate==format.rate &&
                lease.sameOffer.input.channels==format.channels && lease.sameOffer.input.monoChannel==1;
        }
        std::optional<h::ReviewFormat> preparedMix(t::Port& p) noexcept override {
            auto* const actual=dynamic_cast<Sent*>(&p);
            if(owner!=std::this_thread::get_id() || !actual || !actual->inspected) return {};
            ++checks;
            if(sdk.state.lateMask || (checks==2 && sdk.state.staleOnPrepare)) return h::ReviewFormat{48000,2,9};
            return stereo;
        }
    };
    std::unique_ptr<Worker> ownerThread() noexcept override try {return std::make_unique<Owner>(*this);}
    catch(...) {return {};}
};

int main() try {
    Temp folder;
    auto sdk=std::make_shared<SDK>();
    const auto cookies=std::make_shared<Cookies>();
    const auto permission=std::make_shared<Grant>();
    auto exclusive=std::make_shared<Exclusive>();
    w::Bridge off(sdk,cookies,permission,false,w::Mode::retainedReviewCandidate);
    off.appear();
    check(off.refresh(true).empty() && !off.mayReview(),"candidate default off");
    w::Bridge bridge(sdk,cookies,permission,true,w::Mode::retainedReviewCandidate);
    bridge.appear();
    const auto v=[&]{return bridge.view().version;};
    const auto wait=[&](auto predicate,const char* why){
        for(int i=0;i<650 && !predicate();++i) {
            bridge.tick();std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        bridge.tick();check(predicate(),why);
    };
    const auto authorize=[&]{
        const auto rows=bridge.refresh(true);
        check(rows.size()==2 && !rows[1].rate && !rows[1].channels &&
              !bridge.choose(v(),rows[1].catalog,rows[1].object,0) &&
              !bridge.chooseExact(v(),rows[1].catalog,rows[1].object,false) &&
              bridge.chooseExact(v(),rows[1].catalog,rows[1].object,true),"shape unknown exact row");
        const auto selected=bridge.selectedUnformattedRow();
        check(selected && selected->object==rows[1].object && !selected->channels,"shown exact identity, not a format");
        const auto pick=bridge.chooseFolder(v(),true);
        check(bridge.finishFolder(pick,folder.p,true),"review folder");
        check(!bridge.mayReview() && !bridge.verifiedFormat() && bridge.askPermission(v(),true),"authorization gesture");
        bridge.tick();
        check(bridge.mayReview() && !bridge.view().mayStart,"authorized but no review/record");
    };
    const auto review=[&]{
        check(!bridge.reviewFormat(v(),false) && bridge.reviewFormat(v(),true),"explicit Review");
        wait([&]{return bridge.verifiedFormat()==stereo;},"verified format");
        check(!bridge.view().mayStart && !bridge.confirmChannel(v(),2,true) &&
              !bridge.confirmChannel(v(),1,false) && bridge.confirmChannel(v(),1,true) &&
              bridge.view().mayStart,"separate exact channel");
    };
    authorize(); review();
    check(!sdk->state.ports && !sdk->legacyShapeCalls && !sdk->legacyTakes &&
          !bridge.start(v(),false,folder.p/"not-action",exclusive),"review never starts a client");
    check(bridge.start(v(),true,folder.p/"good",exclusive),"third positive Start");
    wait([&]{return bridge.view().stage==w::ui::Stage::recording;},"actual start");
    sdk->state.packets=1;
    wait([&]{return sdk->state.released==1;},"captured packet");
    check(bridge.stop(v(),true),"stop button");
    sdk->state.packets=2;
    wait([&]{return bridge.mayLeave();},"positive drain");
    const auto path=folder.p/"good"/"raw.wav";
    check(bridge.view().publishedRaw==path && !bridge.verifiedFormat(),"format consumed");
    std::ifstream wav(path,std::ios::binary);
    const std::vector<unsigned char> b{std::istreambuf_iterator<char>(wav),{}};
    check(b.size()==50 && b.at(22)==1 && b.at(34)==24 && b.at(46)==0x40 && b.at(49)==0xc0,"exact right PCM24");
    const auto prepared=sdk->state.prepared.load();
    const auto started=sdk->state.started.load();
    for(unsigned caseNo=0;caseNo<4;++caseNo){
        sdk->state.packets=0;
        authorize();review();
        sdk->state.finalMask=caseNo==0;
        sdk->state.lateMask=caseNo==1;
        sdk->state.staleOnPrepare=caseNo==2;
        sdk->state.unbound=caseNo==3;
        const auto rejected=folder.p/("mask-"+std::to_string(caseNo));
        check(bridge.start(v(),true,rejected,exclusive),"separate authorized start intent");
        wait([&]{return bridge.mayLeave();},"failed format closed");
        check(sdk->state.started==started && sdk->state.prepared==prepared && !w::fs::exists(rejected) &&
              bridge.view().publishedRaw.empty(),"mask-only drift admitted Initialize");
    }
    sdk->state.staleOnPrepare=false;
    sdk->state.unbound=false;
    authorize();
    sdk->state.readBarrier=true;
    check(bridge.reviewFormat(v(),true),"read enters exact worker");
    wait([&]{return sdk->state.reading.load();},"review barrier");
    check(bridge.cancel(v(),true) && !bridge.mayLeave() && !bridge.verifiedFormat(),"await review acknowledgement");
    sdk->state.readBarrier=false;
    wait([&]{return bridge.mayLeave();},"cancelled review returned");
    check(!bridge.verifiedFormat() && !bridge.view().mayStart,"late review resurrected grant");
    authorize();review();
    ++permission->revision;
    bridge.tick();
    wait([&]{return bridge.mayLeave();},"withdrawn reviewed client drains");
    check(!bridge.verifiedFormat() && !bridge.start(v(),true,folder.p/"revoked",exclusive),"stale grant started");
    std::cout<<"PASS exact retained WinRT review: unknown shape selection, separate gestures, same worker, "
               "no fallback, mask before Initialize, mono PCM24, cancel and revocation.\n";
} catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
