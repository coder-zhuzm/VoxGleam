#include "core/recording/windows_capture_bridge.hpp"
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>

namespace w=voxgleam::recording::windows_capture;
namespace h=w::ho;
namespace t=w::in;
using w::Id;
using h::Access;

void check(bool ok,const char* msg) {if(!ok) throw std::runtime_error(msg);}
struct Temp {
    w::fs::path dir=w::fs::canonical(w::fs::temp_directory_path())/("vg-win-bridge-"+std::to_string(std::random_device{}()));
    Temp(){ check(w::fs::create_directory(dir),"private folder"); }
    ~Temp(){std::error_code e; w::fs::remove_all(dir,e);}
};
struct Exclusive final : w::Bridge::TransportLease {
    std::atomic_bool live{true};
    bool current() const noexcept override {return live.load();}
};
struct Privacy final : h::PermissionSource {
    std::atomic<Access> state{Access::unknown};
    std::atomic<Id> revision{1};
    h::Evidence read(const h::Offer& o) noexcept override {
        if (o.target.pathForActivation()!=L"capture-usb-fake") return {};
        return {o.nonce,o.input.catalog,o.input.incarnation,revision.load(),state.load()};
    }
};
struct Cookies final : h::CookieOwner {
    std::atomic<unsigned> retired{};
    bool revoke(h::Cookie c) noexcept override { if (c!=27) return false; ++retired; return true; }
};
struct Pulse {
    std::atomic<unsigned> give{},used{},started{},closeAttempts{},released{};
    std::atomic_bool holdClose{},lose{},wrong{},ownerGone{};
};
struct FakePort final : t::Port {
    h::Offer offer;
    Pulse& pulse;
    unsigned consumed{};
    bool borrowed{};
    std::array<float,4> data{.25f,.5f,.125f,-.5f};
    FakePort(h::Offer o,Pulse& p):Port(Synthetic::pathOnlyFixture),offer(std::move(o)),pulse(p) {}
    t::AuthorizedIdentity identity() const noexcept override {
        return {pulse.wrong?L"other":offer.target.pathForActivation(),offer.nonce,
                offer.input.catalog,offer.input.incarnation,true,true};
    }
    t::wf::Access permission() const noexcept override {return Access::allowed;}
    t::wf::NativeFormat inspect() noexcept override {return {48000,2,8,true};}
    t::Traffic prepare() noexcept override {return t::Traffic::ready;}
    t::Traffic start() noexcept override {++pulse.started; return t::Traffic::ready;}
    t::Traffic wait() noexcept override {
        if (pulse.lose) return t::Traffic::deviceLost;
        // Owner returns to the transport each millisecond for revocation.
        if (consumed==pulse.give) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return consumed<pulse.give?t::Traffic::ready:t::Traffic::idle;
    }
    t::Traffic packet(t::wf::PacketView& out) noexcept override {
        if (pulse.lose) return t::Traffic::deviceLost;
        if (consumed>=pulse.give) return t::Traffic::idle;
        if (borrowed) return t::Traffic::faulty;
        borrowed=true;
        out={std::as_bytes(std::span(data)),2,100+std::uint64_t(consumed)*2,true,false,false};
        ++consumed;
        ++pulse.used;
        return t::Traffic::packet;
    }
    bool release() noexcept override {
        if(!borrowed) return false;
        borrowed=false; ++pulse.released; return true;
    }
    t::raw::Drain closeAndDrain() noexcept override {
        ++pulse.closeAttempts;
        return borrowed || pulse.holdClose?t::raw::Drain::unknown:t::raw::Drain::closedAndDrained;
    }
};
struct SDK final : w::Backend {
    bool listOnly{};
    unsigned refreshes{},asks{};
    Pulse pulse;
    std::shared_ptr<h::Broker> pending;
    std::optional<h::Offer> requestOffer;
    w::sel::Read read(const w::sel::Refresh& ticket) override {
        if (!ticket.claim()) return {};
        ++refreshes;
        return {w::sel::Status::listed,{{L"capture-usb-fake",L"同名",true,true},
                                      {L"capture-other-fake",L"同名",true,true},
                                      {L"speaker-fake",L"Speakers",true,false}},0};
    }
    t::wf::NativeFormat shape(const t::act::Target& input) noexcept override {
        return input.active() && !listOnly?t::wf::NativeFormat{48000,2,8,true}:t::wf::NativeFormat{};
    }
    bool request(const std::shared_ptr<h::Broker>& broker,Id id) noexcept override try {
        ++asks;
        pending=broker; requestOffer=broker->claimActivation(id);
        return bool(requestOffer);
    } catch (...) {return false;}
    void reply() {
        check(bool(requestOffer),"expected explicit request");
        auto o=*requestOffer; requestOffer.reset();
        // Simulate successful activation regardless of the platform privacy
        // authority. Broker independently rejects unknown policy evidence.
        pending->completeActivation(o.nonce,27,pending->permission(o),h::Finish::unavailable);
        pending.reset();
    }
    struct Owner final : Worker {
        explicit Owner(Pulse& p):pulse(p) {}
        Pulse& pulse;
        ~Owner() override {pulse.ownerGone=true;}
        std::optional<Delivered> take(const std::shared_ptr<h::Broker>& b,Id id) noexcept override try {
            const auto x=b->claimStart(id,true);
            if (!x) return {};
            const bool retired=const_cast<h::CookieOwner*>(b->cookieOwner())->revoke(x->exactCookie);
            auto actual=b->completeStart(*x,true,retired);
            if (!actual) return {};
            return Delivered{*actual,std::make_unique<FakePort>(actual->sameOffer,pulse)};
        } catch (...) {return {};}
    };
    std::unique_ptr<Worker> ownerThread() noexcept override try {return std::make_unique<Owner>(pulse);}
    catch (...) {return {};}
};

int main() try {
    Temp temp;
    const auto parent=temp.dir/w::fs::path(u8"干声 验收");
    check(w::fs::create_directory(parent),"localized folder");
    auto sdk=std::make_shared<SDK>();
    auto cookies=std::make_shared<Cookies>();
    auto privacy=std::make_shared<Privacy>();
    auto muted=std::make_shared<Exclusive>();
    w::Bridge off(sdk,cookies,privacy);
    off.appear();
    check(off.view().next==w::ui::Need::hidden && off.refresh(true).empty(),"default gate");
    w::Bridge missing(sdk,cookies,{},true);
    missing.appear();
    check(missing.view().next==w::ui::Need::hidden && missing.refresh(true).empty(),"missing true permission owner");
    w::Bridge bridge(sdk,cookies,privacy,true);
    const auto version=[&] {return bridge.view().version;};
    bridge.appear();
    check(!sdk->asks && !sdk->refreshes && !sdk->pulse.started,"startup native activity");
    const auto wait=[&](auto finished,const char* name) {
        for (int i=0;i<350 && !finished();++i) {
            bridge.tick();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        bridge.tick();
        check(finished(),name);
    };
    sdk->listOnly=true;
    check(bridge.refresh(true).empty() && bridge.lastIssue()==w::Issue::exactFormatUnavailable,
          "default shape guessed");
    sdk->listOnly=false;
    auto rows=bridge.refresh(true);
    check(rows.size()==2 && rows.front().name.find("capture")==std::string::npos &&
          !bridge.choose(version(),rows.front().catalog-1,rows.front().object,1),"stale catalog or leak");
    const auto pick=[&] {
        auto v=bridge.refresh(true);
        check(!v.empty() && bridge.choose(version(),v.front().catalog,v.front().object,1),"exact scoped USB");
        const auto folder=bridge.chooseFolder(version(),true);
        check(folder && bridge.finishFolder(folder,parent,true),"explicit directory");
    };
    const auto ask=[&] {
        check(bridge.askPermission(version(),true) && !bridge.askPermission(version(),true),"explicit one use");
    };
    const auto grant=[&] {ask(); sdk->reply(); bridge.tick(); check(bridge.view().mayStart,"grant rejected");};
    pick();
    check(!bridge.askPermission(version(),false) && !bridge.start(version(),true,parent/"before",muted),
          "metadata impersonated earlier authorized start");
    ask(); sdk->reply(); bridge.tick();
    check(!bridge.view().mayStart && !sdk->pulse.started && cookies->retired==1,
          "successful HRESULT or cookie was permission");
    privacy->state=Access::allowed;
    grant();
    check(!sdk->pulse.started && !bridge.start(version(),false,parent/"no-click",muted) &&
          !bridge.start(version(),true,temp.dir/"outside",muted),"authorization automatically started");
    check(bridge.start(version(),true,parent/"ok",muted),"separate explicit start");
    wait([&]{return bridge.view().stage==w::ui::Stage::recording;},"start ack");
    sdk->pulse.give=1;
    wait([&]{return sdk->pulse.released==1;},"the packet was not received and returned");
    check(bridge.stop(version(),true),"stop click");
    sdk->pulse.give=2;
    wait([&]{return bridge.mayLeave();},"drain");
    const auto wave=parent/"ok"/"raw.wav";
    check(bridge.view().publishedRaw==wave && !bridge.view().mayStart,"held reusable authorization");
    std::ifstream file(wave,std::ios::binary);
    const std::vector<unsigned char> bytes{std::istreambuf_iterator<char>(file),{}};
    check(bytes.size()==50 && bytes.at(22)==1 && bytes.at(34)==24 && bytes.at(46)==0x40 &&
          bytes.at(49)==0xc0,"raw PCM24 right lane, no render/mix");
    sdk->pulse.give=0; grant();
    check(bridge.start(version(),true,parent/"unplug",std::make_shared<Exclusive>()),"unplug start");
    wait([&]{return bridge.view().stage==w::ui::Stage::recording;},"unplug start ack");
    sdk->pulse.holdClose=true;
    bridge.remove(bridge.view().input.catalog,bridge.view().input.input);
    wait([&]{return sdk->pulse.closeAttempts>1;},"unplug didn't request close");
    bridge.leave();
    check(!bridge.mayLeave() && bridge.view().publishedRaw.empty(),"uncertain close looked closed");
    sdk->pulse.holdClose=false;
    wait([&]{return bridge.mayLeave();},"positive close not applied");
    check(!w::fs::exists(parent/"unplug"),"unplug published partial take");
    bridge.appear(); pick(); grant();
    check(bridge.start(version(),true,parent/"revoked",std::make_shared<Exclusive>()),"revoked start");
    wait([&]{return bridge.view().stage==w::ui::Stage::recording;},"revoked start ack");
    ++privacy->revision; // same text status but revocation of the exact proof
    wait([&]{return bridge.mayLeave();},"changed permission revision");
    check(!w::fs::exists(parent/"revoked") && bridge.view().publishedRaw.empty(),"old permission published");
    grant();
    const auto started=sdk->pulse.started.load();
    sdk->pulse.wrong=true;
    check(bridge.start(version(),true,parent/"wrong-client",muted),"wrong client preflight");
    wait([&]{return bridge.mayLeave();},"wrong client was not discarded");
    check(sdk->pulse.started==started && !w::fs::exists(parent/"wrong-client"),
          "wrong activated endpoint was started");
    sdk->pulse.wrong=false; grant();
    check(bridge.start(version(),true,parent/"cancel",muted),"cancel start");
    wait([&]{return bridge.view().stage==w::ui::Stage::recording;},"cancel start ack");
    check(bridge.cancel(version(),true),"explicit cancel");
    wait([&]{return bridge.mayLeave();},"cancel drain");
    check(!w::fs::exists(parent/"cancel"),"cancel published");
    ask();
    bridge.leave();
    check(!bridge.mayLeave(),"pending native permission not retained");
    sdk->reply(); bridge.tick();
    check(bridge.mayLeave() && !bridge.view().mayStart,"late authorization reopened");
    std::cout<<"PASS Windows exact capture bridge: injected policy, scope, one-use handoff, distinct Start, "
               "mono PCM24, revoked/removed input, positive drain and late callbacks; no OS audio\n";
    return 0;
} catch (const std::exception& e) {std::cerr<<"FAIL "<<e.what()<<'\n'; return 1;}
