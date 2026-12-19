// SPDX-License-Identifier: MIT
// Real Workbench/route/callback gate; fake SDK and fake app process-slot grant.
#include "apps/desktop/timeline_mac_output_boundary.hpp"
#include <cstdio>
#include <cstdlib>
#include <latch>
#include <thread>

namespace {
namespace n=voxgleam::desktop::timeline_mac_output_boundary;
namespace r=n::route;
namespace o=r::owner;
namespace a=o::a;
namespace w=o::wet;
namespace t=voxgleam::timeline;
constexpr r::Frame base=(1ull<<53)+105;
unsigned checks{};
void expect(bool yes,const char* why){++checks;if(!yes){std::fprintf(stderr,"FAIL %s\n",why);std::exit(1);}}
enum class Call {
    probe,claim,create,disableIn,enableOut,bind,format,hook,init,watch,verify,start,running,
    stop,unwatch,uninit,unhook,dispose,release
};
struct Trace {
    std::vector<Call> log;
    std::string exactUid="fixed.device.uid";
    n::Token token{};
    std::optional<Call> fail;
    std::stop_source slotLife;
    bool withholdSlot{},changeDuringStart{};
    std::atomic<bool> held{};
    bool record(Call call){log.push_back(call);return fail!=call;}
    [[nodiscard]] std::size_t count(Call which)const {return std::ranges::count(log,which);}
};
struct Sdk {
    explicit Sdk(Trace& log):log(log){}
    Trace& log;
    bool observeExactOutput(const r::endpoints::Endpoint& e){
        return log.record(Call::probe)&&e.object==7&&e.uid==log.exactUid&&e.output.channels==2&&e.output.source==2;
    }
    bool createOutputHAL(){return log.record(Call::create);}
    bool disableInputBusOne(){return log.record(Call::disableIn);}
    bool enableOutputBusZero(){return log.record(Call::enableOut);}
    bool bindOutputObject(std::uint32_t exact){return log.record(Call::bind)&&exact==7;}
    bool planarStereo(unsigned rate){return log.record(Call::format)&&rate==48000;}
    bool installRender(n::Token token){log.token=token;return log.record(Call::hook)&&token;}
    bool initialize(){return log.record(Call::init);}
    bool watchExactOutput(const r::endpoints::Endpoint& e,n::Token token){
        return log.record(Call::watch)&&e.object==7&&e.uid==log.exactUid&&token==log.token;
    }
    bool verifyOutputUnit(std::uint32_t exact,unsigned rate){return log.record(Call::verify)&&exact==7&&rate==48000;}
    bool startOutput(){
        std::array l{4.f},r{7.f};
        const auto early=n::CallbackRegistry::deliver(log.token,{l.data(),r.data(),4,4,1});
        expect(early.disposition==n::SubmitBlock::silence&&!early.malformed&&l[0]==0.f&&r[0]==0.f,
               "valid early output start callback really zeroes buffers, not a parameter error");
        if(log.changeDuringStart)log.exactUid="replacement.uid";
        return log.record(Call::start);
    }
    bool running(){return log.record(Call::running);}
    bool stopOutput(){return log.record(Call::stop);}
    bool unwatch(){return log.record(Call::unwatch);}
    bool uninitialize(){return log.record(Call::uninit);}
    bool removeRender(){return log.record(Call::unhook);}
    bool dispose(){return log.record(Call::dispose);}
};
struct Slot final:n::ProcessPermit {
    Slot(Trace& trace,n::Selected seen,n::Cookie cb)
        :log(trace),exact(std::move(seen)),cookie(std::move(cb)),live(log.slotLife.get_token()) {}
    ~Slot() override { (void)log.record(Call::release);log.held.store(false); }
    Trace& log;
    const n::Selected exact;
    const n::Cookie cookie;
    const std::stop_token live;
    bool current(const n::Selected& seen,const n::Cookie& cb) const noexcept override {
        return seen==exact&&cb==cookie&&log.held.load()&&!live.stop_requested();
    }
    std::stop_token lifetime() const noexcept override {return live;}
};
struct Harness {
    const t::SourceStamp source{3,61,48000,77,18};
    const t::Editor editor=*t::Editor::create(48000,std::array{t::Clip{5,source,{1,5},base}},std::array{source});
    const w::Window selected{{{4},30,1,24},21,25,{base,base+5}};
    const r::endpoints::Endpoint endpoint{"fixed.device.uid",7,"Review",{1,4},{2,2},
                                           r::endpoints::Transport::builtIn,48000};
    std::stop_source outputLife,graphLife,wetLife;
    const o::Output output{8,7,9,48000,outputLife.get_token()};
    const r::Graph graph{14,15,21,graphLife.get_token()};
    r::SharedTimelineCursor cursor{base};
    Trace log;
    n::Unit<Sdk> sdk{[this]{return std::make_unique<Sdk>(log);},
        [this](const n::Selected& seen,const n::Cookie& cookie)->std::shared_ptr<const n::ProcessPermit>{
            (void)log.record(Call::claim);
            if(log.withholdSlot || log.held.exchange(true))return {};
            return std::make_shared<const Slot>(log,seen,cookie);
        }};
    r::Route backend{cursor,{
        [this]{return r::Catalog{graph,8,{true,{endpoint}},r::Reviewed{graph,output,endpoint}};},
        [this](const auto& selected,const auto& cookie){return sdk.begin(selected,cookie);},
        [this](const auto& selected,const auto& cookie){return sdk.drain(selected,cookie);}
    }};
    [[nodiscard]] w::Observation observation() const {
        return {selected,&editor,{{{source,11},[](auto,auto l,auto r,auto) {
            std::ranges::fill(l,.25f);std::ranges::fill(r,-.125f);return l.size();
        }}}};
    }
    o::Owner owner{{
        [this]{return o::Live{{selected,48000,cursor.current(),{}},
            backend.invalidated()||sdk.invalidated()?std::nullopt:std::optional{output},true};},
        [this](const auto& selected,std::stop_token stop) {
            return w::preview(selected,[this]{return observation();},stop);
        },
        [this](const auto& authority,std::stop_token stop)->std::optional<o::SourceWitness> {
            if(!authority.current(observation()) || stop.stop_requested())return {};
            return o::SourceWitness{{{source,11},wetLife.get_token()}};
        },
        [this](const auto& seen,t::Frame old,t::Frame now){return seen.window==selected&&cursor.seek(old,now);},
        [this](const auto& p){return backend.begin(p);},
        [this](const auto& p){return backend.close(p);}
    }};
    a::State ui;
    void refresh(){
        owner.service();
        if(auto discarded=ui.refresh(owner.projection()))owner.discard(*discarded);
    }
    void stage(){
        refresh();
        const auto ticket=ui.begin();expect(bool(ticket),"explicit prepare");
        auto result=owner.render(*ticket);
        expect(!sdk.occupied()&&ui.complete(*ticket,result).stage,"offline write-free prepare does not call SDK");
        owner.stage(*ticket,std::move(result));refresh();
    }
    [[nodiscard]] bool play(){
        const auto op=ui.issue(a::Operation::play);expect(bool(op),"explicit Play gesture");
        const auto result=owner.command(*op);refresh();return result;
    }
    void cancel(){
        if(auto removed=ui.cancel())owner.discard(*removed);
        refresh();
    }
};
}
int main(){
    {
        Harness h;h.log.exactUid="renamed UID on same AudioObject";
        h.stage();
        expect(h.log.log.empty()&&!h.play()&&h.log.log==std::vector{Call::probe}&&!h.backend.occupied(),
               "same object different exact UID rejects before slot or native creation");
    }
    {
        Harness h;h.log.withholdSlot=true;
        h.stage();
        expect(!h.play()&&h.log.log==std::vector{Call::probe,Call::claim}&&!h.sdk.occupied(),
               "no actual process slot grant means no HAL creation and no dummy route");
    }
    Harness native;
    native.stage();expect(native.log.log.empty()&&native.play()&&native.log.held.load(),"only one explicit Play creates the exact route");
    const std::vector startup{Call::probe,Call::claim,Call::create,Call::disableIn,Call::enableOut,Call::bind,Call::format,
       Call::hook,Call::init,Call::watch,Call::probe,Call::verify,Call::start,Call::running,Call::probe,Call::verify};
    expect(native.log.log==startup&&native.cursor.current()==base,"exact setup sequence, input disable first, no additional/default device");
    const auto oldToken=native.log.token;
    std::array l{4.f,4.f},r{7.f,7.f};
    expect(n::CallbackRegistry::deliver(oldToken,{l.data(),r.data(),8,8,2}).disposition==n::SubmitBlock::audio&&
           l==std::array{.25f,.25f}&&r==std::array{-.125f,-.125f}&&native.cursor.current()==base+2,
           "native two-planar ABI uses exact immutable stereo and common playhead");
    native.cancel();
    const std::vector teardown{Call::stop,Call::unwatch,Call::uninit,Call::unhook,Call::dispose,Call::release};
    expect(!native.log.held.load()&&!native.sdk.occupied()&&
           std::ranges::equal(std::span(native.log.log).subspan(startup.size()),teardown),
           "positive exact teardown then slot release; no optimistic release");
    native.stage();expect(native.play()&&native.log.token!=oldToken,"new exact callback generation");
    l.fill(4.f);r.fill(7.f);
    const auto stale=n::CallbackRegistry::deliver(oldToken,{l.data(),r.data(),8,8,2});
    expect(stale.disposition==n::SubmitBlock::drop&&!stale.malformed&&l[0]==4.f&&r[0]==7.f&&
           native.cursor.current()==base+2,"old numeric cookie does not write replacement buffers or cursor");
    n::CallbackRegistry::revoke(oldToken);
    expect(n::CallbackRegistry::current(native.log.token),"old device listener cannot revoke new route");
    const auto invalid=n::CallbackRegistry::deliver(native.log.token,{l.data(),r.data(),4,8,2});
    expect(invalid.malformed&&invalid.disposition==n::SubmitBlock::drop,"only genuinely malformed current buffers produce parameter fault");
    native.refresh();expect(!native.log.held.load()&&!native.sdk.occupied(),"native invalidation closes exact route");

    {
        Harness h;h.stage();expect(h.play(),"native EOF fixture");
        std::array<float,8> eofL{},eofR{};
        expect(n::CallbackRegistry::deliver(h.log.token,{eofL.data(),eofR.data(),32,32,8}).disposition==n::SubmitBlock::audio&&
               h.cursor.current()==base+5&&eofL[4]==0.f&&eofL[5]==0.f,"final callback emits bounded tail and stops");
        eofL.fill(8.f);eofR.fill(9.f);
        const auto eof=n::CallbackRegistry::deliver(h.log.token,{eofL.data(),eofR.data(),32,32,8});
        expect(eof.disposition==n::SubmitBlock::silence&&!eof.malformed&&eofL==std::array<float,8>{}&&
               eofR==std::array<float,8>{}&&h.cursor.current()==base+5,"expected EOF is real zero-filled silence, not error or rewind");
        h.refresh();expect(!h.sdk.occupied()&&h.log.count(Call::start)==1,"EOF positive close, no reopen");
    }
    {
        Harness h;h.log.changeDuringStart=true;h.stage();
        expect(!h.play()&&h.log.count(Call::start)==1&&h.log.count(Call::stop)==1&&h.log.count(Call::release)==1&&
               !h.log.held&&!h.sdk.occupied(),"UID changes during start: unarmed and positively drained without fallback");
    }
    {
        Harness h;h.stage();expect(h.play(),"fake route starts");
        h.log.fail=Call::unwatch;h.cancel();
        expect(h.log.held&&h.sdk.occupied()&&h.backend.occupied()&&
               h.log.count(Call::stop)==1&&h.log.count(Call::dispose)==0,"listener remove failure quarantines and prevents dispose/reuse");
        h.log.fail.reset();
        expect(h.owner.retryClose()&&!h.log.held&&!h.sdk.occupied()&&h.log.count(Call::stop)==1&&h.log.count(Call::dispose)==1,
               "explicit retry preserves exact cleanup order");
    }
    {
        Harness h;h.stage();expect(h.play(),"fake slot lease available");
        h.log.slotLife.request_stop();
        expect(h.sdk.invalidated()&&h.log.held&&!n::CallbackRegistry::current(h.log.token),
               "independent process-slot revoke invalidates exact callback but retains held slot");
        h.refresh();expect(!h.log.held&&!h.sdk.occupied(),"owner drains revoked process lease");
    }

    Harness race;race.stage();expect(race.play(),"native callback race fixture");
    std::latch beforeSubmit(1),release(1),actionFlags(1),finishABI(1);
    n::CallbackRegistry::Outcome held;
    std::array left{4.f},right{7.f};
    const auto token=race.log.token;
    bool flagsTouched=false;
    std::jthread callback([&] {
        held=n::CallbackRegistry::insideNativeThunk(token,n::CallbackRegistry::Outcome{},
            [&](const n::CallbackRegistry::Entered& admitted) noexcept {
                const auto out=admitted.deliverAtGate({left.data(),right.data(),4,4,1},[&]() noexcept {
                    beforeSubmit.count_down();release.wait();
                });
                actionFlags.count_down();finishABI.wait();
                flagsTouched=true; // simulates real AU thunk's final flag mutation
                return out;
            });
    });
    beforeSubmit.wait();
    race.cancel();
    expect(race.log.held&&race.sdk.occupied()&&race.log.count(Call::stop)==1&&race.log.count(Call::unwatch)==0&&
           race.log.count(Call::uninit)==0&&race.log.count(Call::unhook)==0&&race.log.count(Call::dispose)==0,
           "positive stop seals admission; entered native callback prevents all destructive teardown");
    bool staleTouched=false;
    const auto staleEntry=n::CallbackRegistry::insideNativeThunk(token,n::CallbackRegistry::Outcome{},
         [&](const n::CallbackRegistry::Entered&) noexcept {staleTouched=true;return n::CallbackRegistry::Outcome{};});
    expect(staleEntry.disposition==n::SubmitBlock::drop&&!staleTouched,"sealed admission protects even native shape and flags");
    release.count_down();actionFlags.wait();
    expect(!race.owner.retryClose()&&race.log.held&&race.log.count(Call::stop)==1&&race.log.count(Call::dispose)==0,
           "teardown remains held AFTER packet fill until the native flag access exits");
    finishABI.count_down();callback.join();
    expect(flagsTouched&&held.disposition==n::SubmitBlock::silence&&left[0]==0.f&&right[0]==0.f&&race.cursor.current()==base+1,
           "already committed cursor not rewound, but retired callback feeds no audio to SDK");
    expect(race.owner.retryClose()&&!race.log.held&&!race.sdk.occupied()&&race.log.count(Call::dispose)==1,
           "positive full-thunk drain permits exact disposal and releases once");
    std::printf("PASS %u exact Mac native output boundary checks (fake SDK, no hardware)\n",checks);
}
