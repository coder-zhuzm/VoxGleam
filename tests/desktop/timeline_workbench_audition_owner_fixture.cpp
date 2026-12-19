// SPDX-License-Identifier: MIT
// No files, JUCE windows, device discovery or native output calls.
#include "apps/desktop/timeline_workbench_audition_owner.hpp"
#include <cstdio>
#include <cstdlib>

namespace o=voxgleam::desktop::timeline_workbench_audition;
namespace a=o::a;
namespace w=o::wet;
namespace t=voxgleam::timeline;
using Op=a::Operation;
using Tr=a::TransportState;
constexpr t::Frame base=(1ull<<54)+100;
unsigned assertions{};
void expect(bool value,const char* why) {
    ++assertions;if(!value){std::fprintf(stderr,"FAIL %s\n",why);std::exit(1);}
}
int sample(const o::Playback& p,t::Frame frame,unsigned channel) {
    const auto& wave=p.program->rendered;
    const auto at=44+6*(frame-wave.startFrame)+3*channel;
    unsigned code{};
    for(unsigned i=0;i<3;++i)code|=unsigned(static_cast<unsigned char>(wave.wav.at(at+i)))<<(8*i);
    return code<0x800000?static_cast<int>(code):static_cast<int>(code)-0x1000000;
}

struct Fixture {
    const t::SourceStamp stamp{1,19,48000,42,25};
    const t::Editor editor=*t::Editor::create(48000,
          std::array{t::Clip{7,stamp,{3,9},base+2},t::Clip{8,stamp,{0,2},base+10}},std::array{stamp});
    std::stop_source outputLife,wetLife;
    o::Live model{{{{{5},13,1,7},22,11,{base,base+13}},48000,base-1,{}},
                   o::Output{9,4,8,48000,outputLife.get_token()},true};
    std::optional<o::Playback> heard;
    unsigned renders{},verifies{},seeks{},starts{},closes{};
    t::Id lease{51},ticketSequence{},gestureSequence{};
    bool revokeNextObservation{},armRevokeAfterCheck{};
    bool moveDuringCheck{},beginOk=true,closeOk=true,revokeDuringBegin{},revokeDuringCheck{},wrongWitness{};
    [[nodiscard]] w::Observation observation() const {
        return {model.timeline.window,&editor,{{{stamp,lease},[](t::Frame f,auto l,auto r,auto) {
            for(std::size_t i=0;i<l.size();++i) {
                l[i]=float(f+i+1)/16.0f;r[i]=-float(f+i+1)/32.0f;
            }
            return l.size();
        }}}};
    }
    o::Owner owner{{
        [this]{
            if(revokeNextObservation){revokeNextObservation=false;outputLife.request_stop();}
            return model;
        },
        [this](const w::Window& win,std::stop_token stop){
            ++renders;return w::preview(win,[this]{return observation();},stop);
        },
        [this](const w::Authority& exact,std::stop_token stop)->std::optional<o::SourceWitness>{
            ++verifies;
            if(moveDuringCheck){moveDuringCheck=false;++model.timeline.playhead;}
            if(revokeDuringCheck)outputLife.request_stop();
            if(armRevokeAfterCheck){armRevokeAfterCheck=false;revokeNextObservation=true;}
            if(stop.stop_requested() || !exact.current(observation()))return {};
            return o::SourceWitness{{{stamp,lease+unsigned(wrongWitness)},wetLife.get_token()}};

        },
        [this](const a::Ticket& ticket,t::Frame prior,t::Frame next){
            if(ticket.stop.stop_requested() || !model.visible || ticket.window!=model.timeline.window ||
               prior!=model.timeline.playhead)return false;
            ++seeks;model.timeline.playhead=next;return true;
        },
        [this](const o::Playback& p){
            expect(p.permitted() && !heard && p.exactOutput==model.selectedOutput &&
                   p.begin==model.timeline.playhead,"exact open permission only");
            ++starts;heard.emplace(p); // retain even if a partially acquired route fails
            if(revokeDuringBegin)outputLife.request_stop();
            return beginOk;
        },
        [this](const o::Playback& p){
            expect(!p.permitted() && heard && heard->ticket==p.ticket && heard->play==p.play,
                   "exact stop revokes stream first; cannot drain someone else's route");
            ++closes;
            if(!closeOk)return false;
            heard.reset();return true;
        }
    }};
    [[nodiscard]] a::Ticket ticket(const std::stop_source& source){return {model.timeline.window,48000,source.get_token(),++ticketSequence};}
    [[nodiscard]] bool transport(const a::Ticket& t,Tr state){
        const auto s=owner.projection();return s.transport && s.transport->ticket==t && s.transport->state==state;
    }
    [[nodiscard]] a::Command message(const a::Ticket& t,Op op,t::Frame f) {
        return {t,op,f,++gestureSequence};
    }
    [[nodiscard]] bool play(const a::Ticket& t,t::Frame f){return owner.command(message(t,Op::play,f));}
    void stage(const a::Ticket& t){
        auto r=owner.render(t);
        expect(r.status==w::Status::ready,"real synthetic offline render");
        owner.stage(t,std::move(r));
    }
};

int main() {
    Fixture f;
    std::stop_source one,other,diff;
    const auto first=f.ticket(one),wrong=f.ticket(other);
    f.owner.service();
    expect(!f.renders&&!f.verifies&&!f.starts&&!f.seeks&&f.owner.projection().playhead==base-1,"mount reads only published cursor");
    auto fake=w::preview(first.window,[&]{return f.observation();});
    f.owner.stage(wrong,fake);
    expect(!f.owner.projection().transport&&!f.starts&&!f.play(wrong,base-1),"injected render without owner's ticket has no path");
    f.stage(first);
    expect(f.transport(first,Tr::ready)&&!f.starts&&!f.seeks&&f.owner.projection().playhead==base-1,"staged exact immutable buffer silently");
    expect(!f.play(first,base-1)&&!f.play(first,base)&&!f.play(wrong,base-1),"outside, unpainted, and wrong ticket refuse Play");
    expect(f.owner.command(f.message(first,Op::seekBegin,base-1))&&f.seeks==1&&f.starts==0&&
           f.owner.projection().playhead==base,"explicit seek changes the common cursor only");
    f.model.timeline.playhead=base+3;
    expect(!f.play(first,base),"changed shared cursor not rebound");
    expect(f.play(first,base+3)&&f.transport(first,Tr::playing)&&f.heard&&
           sample(*f.heard,base,0)==0 && sample(*f.heard,base+3,0)==2621440 &&
           sample(*f.heard,base+3,1)==-1310720 && sample(*f.heard,base+8,0)==0,
           "explicit start receives exact retained stereo, gaps and absolute origin");
    expect(!f.play(first,base+3)&&f.starts==1,"duplicate Play cannot open another route");
    f.owner.discard(wrong);
    expect(f.heard&&f.closes==0&&f.transport(first,Tr::playing),"unrelated discard does not stop current output");
    const auto original=*f.heard;
    f.model.timeline.playhead=base+5;
    expect(f.owner.command(f.message(first,Op::pause,base+3))&&f.closes==1&&!f.heard&&!original.permitted()&&
           f.transport(first,Tr::ready)&&f.owner.projection().playhead==base+5,"pause retires exact play grant but preserves common cursor");
    expect(f.play(first,base+5)&&f.starts==2&&f.heard->begin==base+5&&f.heard->play!=original.play,
           "explicit resume uses shared cursor and fresh permission");
    f.model.timeline.playhead=base+13;f.owner.service();
    expect(!f.heard&&f.transport(first,Tr::ready)&&f.closes==2&&f.starts==2&&
           !f.play(first,base+13)&&f.owner.projection().playhead==base+13,"exclusive end closes without loop or rewind");
    f.owner.discard(first);

    auto damaged=f.owner.render(wrong);
    damaged.rendered.wav[50]^=1; // same valid header and shape: not the approved exact buffer
    f.owner.stage(wrong,std::move(damaged));
    expect(f.transport(wrong,Tr::rejected)&&!f.heard&&!f.play(wrong,base+8),"a modified payload cannot stage");
    f.owner.discard(wrong);
    auto different=f.ticket(diff);f.stage(different);
    f.model.timeline.playhead=base+2;
    ++f.lease;
    expect(!f.play(different,base+2)&&f.transport(different,Tr::rejected)&&f.starts==2,
           "same UI scope but exact Wet source replaced, caught again at Play");
    f.owner.discard(different);

    std::stop_source scope,clock,fail;
    auto stale=f.ticket(scope);
    auto late=f.owner.render(stale);
    expect(late.status==w::Status::ready,"offline job ready");
    ++f.model.timeline.window.selection;
    f.owner.stage(stale,std::move(late));
    expect(!f.owner.projection().transport&&!f.play(stale,base+2),"selection change defeats late stage");
    const auto current=f.ticket(clock);f.stage(current);
    f.moveDuringCheck=true;
    expect(!f.play(current,base+2)&&f.model.timeline.playhead==base+3&&f.starts==2&&f.transport(current,Tr::ready),
           "changed playhead during native proof cannot trigger stale start");
    f.closeOk=false;
    expect(f.play(current,base+3)&&f.starts==3&&f.heard,"fresh explicit play");
    f.model.visible=false;f.owner.service();
    expect(f.heard&&!f.heard->permitted()&&!f.owner.projection().transport&&f.closes==3,"hide revokes and exact close failure quarantines");
    f.model.visible=true;
    const auto next=f.ticket(fail);
    expect(f.owner.render(next).status!=w::Status::ready&&!f.play(next,base+3)&&f.closes==3,
           "unconfirmed drain blocks next output and does not auto-retry");
    f.closeOk=true;
    expect(f.owner.retryClose()&&f.closes==4&&!f.heard&&f.starts==3,"explicit retry positively drains; never starts");
    f.stage(next);
    f.beginOk=false;
    expect(!f.play(next,base+3)&&f.starts==4&&f.closes==5&&!f.heard&&f.transport(next,Tr::rejected),
           "partial route failure still positively closed and never substituted");
    f.owner.discard(next);

    std::stop_source end;
    const auto final=f.ticket(end);f.beginOk=true;f.stage(final);
    f.revokeDuringBegin=true;
    expect(!f.play(final,base+3)&&f.starts==5&&!f.heard&&f.closes==6&&f.transport(final,Tr::rejected),
           "endpoint grant revoked during start cannot survive current service");
    f.owner.discard(final);
    std::stop_source newRoute,requested;
    f.model.selectedOutput=o::Output{10,4,9,48000,newRoute.get_token()};
    auto visit=f.ticket(requested);f.revokeDuringBegin=false;f.stage(visit);
    expect(f.play(visit,base+3)&&f.heard&&f.starts==6,"fresh output grant required and selected explicitly in host");
    const auto retained=*f.heard;
    f.owner.deny();
    expect(!retained.permitted()&&!f.owner.projection().transport&&f.heard,"close-thread visit revocation is immediate; route held until serial close");
    f.owner.service();
    expect(!f.heard&&f.closes==7&&!f.play(visit,base+3),"retired visit closes promptly and cannot reopen");
    Fixture g;
    std::stop_source stageRequest;
    const auto y=g.ticket(stageRequest);
    auto off=g.owner.render(y);
    g.revokeDuringCheck=true; // during expensive stage recheck
    g.owner.stage(y,std::move(off));
    expect(g.transport(y,Tr::rejected)&&!g.heard&&g.starts==0,"stage cannot publish ready for a revoked output");
    Fixture audited;
    std::stop_source clickSource;
    const auto replay=audited.ticket(clickSource);
    audited.stage(replay);
    audited.model.timeline.playhead=base+2;
    const auto click=audited.message(replay,Op::play,base+2);
    expect(!audited.owner.command({replay,Op::play,base+2,0})&&!audited.heard,
           "painting cannot execute a passive zero-ordinal Play");
    expect(audited.owner.command(click)&&audited.owner.command(audited.message(replay,Op::pause,base+2)),
           "captured explicit Play followed by exact Pause");
    expect(!audited.owner.command(click)&&audited.starts==1&&!audited.heard,
           "identical captured Play cannot replay after Pause at same cursor");
    const auto refused=audited.message(replay,Op::play,base+2);
    audited.model.timeline.playhead=base+3;
    expect(!audited.owner.command(refused),"stale playhead consumes the rejected gesture");
    audited.model.timeline.playhead=base+2;
    expect(!audited.owner.command(refused)&&audited.starts==1,
           "previously rejected Play can't become valid later");
    expect(audited.play(replay,base+2)&&audited.heard&&audited.heard->permitted(),
           "fresh explicit Play succeeds while exact Wet proof is live");
    const auto sameWindow=audited.model.timeline.window;
    const auto beforeRevocation=audited.verifies;
    const auto leaseBeforeClose=*audited.heard;
    audited.wetLife.request_stop();
    expect(!leaseBeforeClose.permitted()&&audited.heard&&audited.model.timeline.window==sameWindow,
           "independent Wet revocation immediately blocks output before owner service");
    audited.owner.service();
    expect(!audited.heard&&audited.closes==2&&audited.verifies==beforeRevocation&&audited.transport(replay,Tr::rejected),
           "service retires stale Wet even with unchanged scope and no disk recheck");
    audited.owner.discard(replay);
    expect(audited.owner.render(replay).status!=w::Status::ready,
           "old render ticket cannot reinstall after discard even without caller token cancellation");

    Fixture replacement;
    std::stop_source priorSource,changedSourceToken;
    const auto same=replacement.ticket(priorSource);
    replacement.stage(same);
    const auto previouslyLive=replacement.wetLife; // keep previous source token live
    replacement.wetLife=changedSourceToken;
    replacement.model.timeline.playhead=base+2;
    expect(!replacement.play(same,base+2)&&replacement.transport(same,Tr::rejected)&&replacement.starts==0 &&
           !previouslyLive.stop_requested(),"same numeric lease with different runtime token cannot replace approval");
    replacement.owner.discard(same);
    const auto bad=replacement.ticket(priorSource);
    replacement.wrongWitness=true;replacement.stage(bad);
    expect(replacement.transport(bad,Tr::rejected)&&replacement.starts==0,"token for a neighboring lease cannot authorize buffer");
    Fixture race;
    std::stop_source raceSource;
    const auto edge=race.ticket(raceSource);
    race.stage(edge);
    race.model.timeline.playhead=base+2;
    race.armRevokeAfterCheck=true;
    expect(!race.play(edge,base+2)&&race.transport(edge,Tr::rejected)&&!race.heard&&race.starts==0&&race.closes==0,
           "output revoked after proof but before exact start is never opened or closed");
    std::printf("PASS %u Workbench selected-window owner checks\n",assertions);
}
