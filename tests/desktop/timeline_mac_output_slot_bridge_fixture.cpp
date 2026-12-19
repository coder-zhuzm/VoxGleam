// SPDX-License-Identifier: MIT
// Real shared process slot, real old owners, fake SDK; never opens hardware.
#include "apps/desktop/timeline_mac_output_slot_bridge.hpp"
#include "core/playback/mac_output_lease.hpp"
#include "core/playback/mac_paired_output.hpp"
#include <cstdio>
#include <cstdlib>

namespace {
namespace b=voxgleam::desktop::timeline_mac_output_slot;
namespace n=b::native;
namespace r=n::route;
namespace o=r::owner;
namespace a=o::a;
namespace w=o::wet;
namespace t=voxgleam::timeline;
namespace analysis=voxgleam::playback::mac_output;
namespace pair=voxgleam::playback::mac_pair_output;
namespace sealed=voxgleam::desktop::completed_vocal;
namespace rec=voxgleam::recording;
unsigned checks{};
void expect(bool yes,const char* why){++checks;if(!yes){std::fprintf(stderr,"FAIL %s\n",why);std::exit(1);}}
const r::endpoints::Endpoint speaker{"fixed.explicit.uid",11,"Stereo",{},{2,7},
                                    r::endpoints::Transport::builtIn,48000};
const r::endpoints::Snapshot list{true,{speaker}};
constexpr sealed::Ticket sealedTicket{3,5,7,9};

struct MonoClips {
    int count=1,length=4,rate=48000;
    std::array<float,4> samples{.25f,.25f,.25f,.25f};
    const float* at(int) const noexcept{return samples.data();}
};
const auto mono=std::make_shared<const MonoClips>();
std::shared_ptr<const sealed::Pair> sealedPair(){
    constexpr unsigned frames=4,rate=48000;
    const auto make=[](unsigned channels) {
        const auto h=rec::pcm24::header(rate,channels,frames*channels*3);
        std::vector<char> bytes(h.begin(),h.end());
        bytes.resize(bytes.size()+frames*channels*3);
        return bytes;
    };
    auto raw=make(1),wet=make(2);
    const auto hash=[](std::span<const char> bytes) {
        rec::recovery::Sha256 h;h.update(bytes.subspan(44));return h.digest();
    };
    const sealed::Receipt proof{sealedTicket,rec::raw_input::Drain::closedAndDrained,
        {sealedTicket.lease,rec::raw_input::Phase::sealed,{rec::TakeStatus::published,frames,{}},20,20+frames,
             rec::raw_input::RecordingKind::rawAndPrintedVocal},rate,hash(raw),hash(wet)};
    auto result=sealed::Pair::prepare(sealedTicket,proof,std::move(raw),std::move(wet));
    expect(bool(result),"canonical sealed Pair for the actual existing owner");
    return std::make_shared<const sealed::Pair>(std::move(*result));
}
struct PairSdk {
    bool started{};
    std::size_t count{};
    pair::Snapshot snapshot() const{return list;}
    bool start(const pair::Endpoint&,unsigned,pair::CallbackLease::Token) noexcept{started=true;++count;return true;}
    bool running() const noexcept{return started;}
    bool close() noexcept{started=false;return true;}
};
struct PairGrant final:pair::ExclusiveLease {
    explicit PairGrant(pair::Selection s):seen(s){}
    pair::Selection seen;
    bool current(const sealed::Ticket& t,pair::Selection s) const noexcept override{return t==sealedTicket&&s==seen;}
};
struct TimelineSdk {
    unsigned& starts;
    unsigned& closes;
    bool& allowDrain;
    bool observeExactOutput(const auto& row){return row==speaker;}
    bool createOutputHAL(){return true;}
    bool disableInputBusOne(){return true;}
    bool enableOutputBusZero(){return true;}
    bool bindOutputObject(std::uint32_t id){return id==speaker.object;}
    bool planarStereo(unsigned rate){return rate==48000;}
    bool installRender(n::Token){return true;}
    bool initialize(){return true;}
    bool watchExactOutput(const auto& row,n::Token){return row==speaker;}
    bool verifyOutputUnit(std::uint32_t id,unsigned rate){return id==speaker.object&&rate==48000;}
    bool startOutput(){++starts;return true;}
    bool running(){return true;}
    bool stopOutput(){return true;}
    bool unwatch(){return allowDrain;}
    bool uninitialize(){return true;}
    bool removeRender(){return true;}
    bool dispose(){++closes;return true;}
};
constexpr t::Frame base=(1ull<<53)+31;
struct Harness {
    const t::SourceStamp media{3,23,48000,77,11};
    const t::Editor editor=*t::Editor::create(48000,std::array{t::Clip{5,media,{0,4},base}},std::array{media});
    const w::Window window{{{6},24,1,19},28,31,{base,base+4}};
    std::stop_source outLife,graphLife,sourceLife;
    const o::Output output{8,11,15,48000,outLife.get_token()};
    const r::Graph graph{16,17,28,graphLife.get_token()};
    const r::Reviewed reviewed{graph,output,speaker};
    std::optional<r::Reviewed> pending;
    n::Cookie pendingCookie;
    std::weak_ptr<const n::ProcessPermit> witness;
    bool stillReviewed=true,drainAllowed=true;
    unsigned starts{},closes{};
    r::SharedTimelineCursor cursor{base};
    b::Bridge bridge{graph,[this](const auto& target,const auto& cookie){
        return stillReviewed&&pending==target&&pendingCookie==cookie&&target==reviewed;
    }};
    n::Unit<TimelineSdk> unit{[this]{return std::make_unique<TimelineSdk>(TimelineSdk{starts,closes,drainAllowed});},
        [this](const auto& selected,const auto& cookie) {
            auto hold=bridge.acquire()(selected,cookie);witness=hold;return hold;
        }};
    r::Route route{cursor,{
        [this]{return r::Catalog{graph,8,list,reviewed};},
        [this](const auto& exact,const auto& cookie){
            pending=exact;pendingCookie=cookie;return unit.begin(exact,cookie);
        },
        [this](const auto& exact,const auto& cookie){return unit.drain(exact,cookie);}
    }};
    [[nodiscard]] w::Observation observation() const {
        return {window,&editor,{{{media,41},[](auto,auto l,auto r,auto){
            std::ranges::fill(l,.125f);std::ranges::fill(r,-.25f);return l.size();
        }}}};
    }
    o::Owner owner{{
        [this]{return o::Live{{window,48000,cursor.current(),{}},unit.invalidated()?std::nullopt:std::optional{output},true};},
        [this](const auto& pick,std::stop_token stop){return w::preview(pick,[this]{return observation();},stop);},
        [this](const auto& authority,std::stop_token stop)->std::optional<o::SourceWitness>{
            if(stop.stop_requested()||!authority.current(observation()))return {};
            return o::SourceWitness{{{media,41},sourceLife.get_token()}};
        },
        [this](const auto&,auto prior,auto next){return cursor.seek(prior,next);},
        [this](const auto& p){return route.begin(p);},
        [this](const auto& p){return route.close(p);}
    }};
    a::State ui;
    void refresh(){
        owner.service();
        if(auto revoked=ui.refresh(owner.projection()))owner.discard(*revoked);
    }
    void stage(){
        refresh();
        const auto ticket=ui.begin();expect(bool(ticket),"explicit selected-window ticket");
        auto ready=owner.render(*ticket);expect(ui.complete(*ticket,ready).stage,"actual offline render");
        owner.stage(*ticket,std::move(ready));refresh();
    }
    [[nodiscard]] bool play(){
        const auto go=ui.issue(a::Operation::play);expect(bool(go),"explicit actual Play");
        const auto ok=owner.command(*go);refresh();return ok;
    }
    void close(){
        if(auto old=ui.cancel())owner.discard(*old);
        refresh();
    }
};
}

int main(){
    analysis::Lease legacy;
    pair::OutputOwner<PairSdk> existingPair;
    const auto pick=existingPair.refresh(true).front().id;
    const auto odd=sealedPair();
    const auto grant=std::make_shared<const PairGrant>(pick);
    expect(existingPair.choose(pick,true),"sealed route's actual explicit output choice");
    const auto playPair=[&]{return existingPair.play(pick,sealedTicket,odd,pair::Lane::printedVocal,0,grant,true);};
    Harness timeline;
    expect(legacy.prepare(speaker,list,mono)!=0&&playPair()==pair::PlayResult::occupied,"legacy excludes actual sealed Pair");
    timeline.stage();
    expect(!timeline.play()&&timeline.starts==0&&timeline.witness.expired()&&legacy.open(),
           "Analysis and Timeline share exact slot; denied Timeline does not steal or open");
    expect(legacy.retire()&&playPair()==pair::PlayResult::playing,"actual Pair owns slot after legacy retires");
    timeline.stage();
    expect(!timeline.play()&&timeline.starts==0&&timeline.witness.expired()&&legacy.prepare(speaker,list,mono)==0,
           "sealed Pair independently excludes Timeline and Analysis");
    expect(existingPair.stop(),"positive Pair close releases shared slot");

    timeline.stillReviewed=false;timeline.stage();
    expect(!timeline.play()&&timeline.starts==0&&legacy.prepare(speaker,list,mono)!=0&&legacy.retire(),
           "real graph proof denial before native claim leaves existing slot free");
    timeline.stillReviewed=true;timeline.stage();
    expect(timeline.play()&&timeline.starts==1&&!timeline.witness.expired()&&timeline.pendingCookie,
           "Timeline claims original global slot with actual gate");
    const auto oldCookie=timeline.pendingCookie;
    const auto oldWitness=timeline.witness;
    auto wrong=timeline.reviewed;++wrong.authority.session;
    expect(!timeline.bridge.revokeExact(wrong,oldCookie)&&
           oldWitness.lock()->current(timeline.reviewed,oldCookie)&&!oldWitness.lock()->current(wrong,oldCookie),
           "permit binds exact reviewed graph and cookie, wrong-session revoke inert");
    const n::Cookie alias(oldCookie.get(),[](const auto*){}); // same address, not the route's actual shared cookie
    expect(!timeline.bridge.revokeExact(timeline.reviewed,alias)&&
           !oldWitness.lock()->current(timeline.reviewed,alias),"numerically equal pointer with wrong ownership cannot revoke or prove the slot");
    expect(!timeline.unit.drain(timeline.reviewed,alias)&&timeline.unit.occupied()&&timeline.closes==0&&
           oldWitness.lock()->current(timeline.reviewed,oldCookie),
           "the native drain boundary also rejects an aliased same-address wrong-owner cookie");
    expect(!timeline.bridge.acquire()(timeline.reviewed,oldCookie)&&legacy.prepare(speaker,list,mono)==0&&
           playPair()==pair::PlayResult::occupied,"no duplicate Timeline grant and both actual older owners excluded");

    timeline.drainAllowed=false;
    expect(timeline.bridge.revokeExact(timeline.reviewed,oldCookie)&&oldWitness.lock()->lifetime().stop_requested()&&
           !oldWitness.lock()->current(timeline.reviewed,oldCookie),"exact same-route revoke silences immediately");
    timeline.refresh();
    expect(timeline.unit.occupied()&&timeline.route.occupied()&&!oldWitness.expired()&&timeline.closes==0&&
           legacy.prepare(speaker,list,mono)==0&&playPair()==pair::PlayResult::occupied,
           "failed native teardown quarantines real slot even with revoked authority");
    expect(!timeline.owner.retryClose()&&legacy.prepare(speaker,list,mono)==0,
           "negative explicit retry does not release another owner's slot");
    timeline.drainAllowed=true;
    expect(timeline.owner.retryClose()&&timeline.closes==1&&oldWitness.expired()&&
           legacy.prepare(speaker,list,mono)!=0&&legacy.retire(),
           "positive exact close+drain drops the last permit and same slot can be handed over");

    timeline.stage();
    expect(timeline.play()&&timeline.pendingCookie!=oldCookie&&timeline.starts==2,
           "new explicit Timeline Play receives new distinct slot holder");
    expect(!timeline.bridge.revokeExact(timeline.reviewed,oldCookie)&&
           timeline.witness.lock()->current(timeline.reviewed,timeline.pendingCookie),
           "old cookie cannot revoke or release the replacement holder");
    timeline.graphLife.request_stop();
    expect(timeline.witness.lock()->lifetime().stop_requested()&&legacy.prepare(speaker,list,mono)==0,
           "independently revoked real graph stays occupied until positive close");
    timeline.refresh();
    expect(timeline.witness.expired()&&!timeline.unit.occupied()&&timeline.closes==2&&
           playPair()==pair::PlayResult::playing&&existingPair.stop(),
           "positive drain after graph revocation releases unified slot for actual Pair");
    expect(!timeline.bridge.acquire()(timeline.reviewed,oldCookie),"expired graph cannot mint another process output permit");

    Harness retired;
    const auto acquire=retired.bridge.acquire();
    retired.stage();expect(retired.play(),"optional second Workspace obtains actual slot");
    retired.bridge.retire();
    expect(!acquire(retired.reviewed,retired.pendingCookie)&&retired.witness.lock()->lifetime().stop_requested()&&
           legacy.prepare(speaker,list,mono)==0,"visit retirement revokes saved Acquire and still excludes old owners");
    retired.refresh();
    expect(retired.witness.expired()&&legacy.prepare(speaker,list,mono)!=0&&legacy.retire(),
           "retired Workspace drains then legacy resumes");
    std::printf("PASS %u common process-output slot checks (legacy, sealed Pair, Timeline; no hardware)\n",checks);
}
