#pragma once

// Hardware-free exact selector, permission and retained-client fakes.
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
inline void check(bool success,const char* what){if(!success) throw std::runtime_error(what);}
struct Temp {
    w::fs::path p=w::fs::canonical(w::fs::temp_directory_path())/("vg-review-bridge-"+std::to_string(std::random_device{}()));
    Temp(){check(w::fs::create_directory(p),"private temp");}
    ~Temp(){std::error_code e; w::fs::remove_all(p,e);}
};
struct Grant final : h::PermissionSource {
    std::atomic<h::Access> access{h::Access::allowed};
    std::atomic<Id> revision{1};
    std::atomic<h::Broker*> changeDuringSubmit{};
    h::Evidence read(const h::Offer& o) noexcept override {
        const h::Evidence snapshot{o.nonce,o.input.catalog,o.input.incarnation,revision.load(),access.load()};
        if(auto* broker=changeDuringSubmit.exchange(nullptr)) {
            auto replacement=snapshot;
            replacement.policyRevision=++revision;
            broker->observe(o.nonce,replacement);
        }
        return snapshot;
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
    unsigned legacyShapeCalls{},legacyTakes{},blockedSubmissions{};
    std::shared_ptr<Grant> guard;
    bool injectSubmissionRace{};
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
        if(guard) {
            if(std::exchange(injectSubmissionRace,false)) guard->changeDuringSubmit=broker.get();
            if(!broker->maySubmit(nonce)) {
                ++blockedSubmissions;
                broker->completeActivation(nonce,0,{},h::Finish::denied);
                return false;
            }
        }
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
