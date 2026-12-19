// SPDX-License-Identifier: MIT
// No JUCE, devices, I/O, or external paths. Run with C++20.
#include "apps/desktop/timeline_audition_intent.hpp"
#include <cstdio>
#include <cstdlib>

namespace a=voxgleam::desktop::timeline_audition;
namespace w=a::wet;
namespace t=voxgleam::timeline;
using enum a::Notice;
using Op=a::Operation;
using Tr=a::TransportState;
unsigned checks{};
void expect(bool ok,const char* why) {
    ++checks;if(!ok){std::fprintf(stderr,"FAIL %s\n",why);std::exit(1);}
}
int main() {
    constexpr t::Frame base=(1ull<<54)+17; // no round trip through double/UI slider
    const t::SourceStamp stamp{7,8,48000,470,50};
    std::array stamps{stamp};
    auto e=t::Editor::create(48000,std::array{t::Clip{5,stamp,{2,10},base+2}},stamps);
    expect(bool(e),"valid editor");
    const w::Window selected{{{7},25,1,9},24,11,{base,base+12}};
    auto snap=a::Snapshot{selected,48000,base-1,{}};
    auto now=[&] {return w::Observation{snap.window,&*e,{{{stamp,31},[](auto,auto l,auto r,auto) {
        std::ranges::fill(l,.25f);std::ranges::fill(r,-.25f);return l.size();
    }}}};};
    a::State ui;
    expect(!ui.begin() && !ui.command(Op::play),"initial state unavailable and inert");
    expect(!ui.refresh(snap) && !ui.busy() && !ui.command(Op::seekBegin),"painting explicit window is inert");

    auto first=ui.begin();
    expect(first && first->request && ui.notice()==rendering && !ui.begin() && !ui.command(Op::play),"one live prepare only");
    snap.transport=a::Transport{*first,Tr::ready}; // can't prove already installed while still rendering
    expect(!ui.refresh(snap) && !ui.command(Op::play) && ui.notice()==rendering,"early transport ack ignored");
    snap.transport.reset();
    auto preview=w::preview(first->window,now,first->stop);
    expect(preview.status==w::Status::ready && preview.rendered.startFrame==base,"exact absolute preview window");
    expect(ui.complete(*first,preview).stage && ui.notice()==staging && !ui.command(Op::play),"successful render is staging only");
    expect(!ui.complete(*first,preview).stage,"duplicate completion not staged");
    expect(!ui.refresh(snap) && !ui.command(Op::seekBegin),"await actual transport receipt");
    snap.transport=a::Transport{*first,Tr::ready};
    expect(!ui.refresh(snap) && ui.notice()==a::Notice::ready && !ui.command(Op::play),"outside left boundary not allowed to play");
    auto paintSeek=ui.command(Op::seekBegin);
    expect(paintSeek && !paintSeek->gesture,"passive button paint does not authorize a gesture");
    auto seek=ui.issue(Op::seekBegin);
    expect(seek && seek->gesture==1 && seek->observedPlayhead==base-1 && seek->ticket.window.extent.begin==base,
           "explicit seek hands absolute frames, no play");
    snap.playhead=base;
    expect(!ui.refresh(snap) && !ui.command(Op::seekBegin) && ui.command(Op::play)->observedPlayhead==base,"no double or implicit seek");
    const auto click=ui.issue(Op::play);
    expect(click && click->gesture==2 && click->ticket==first,"actual Play has a distinct per-ticket command id");
    snap.playhead=base+11;
    expect(!ui.refresh(snap) && ui.command(Op::play)->observedPlayhead==base+11,"resume exact common frame");
    snap.playhead=base+12;
    expect(!ui.refresh(snap) && !ui.command(Op::play),"exclusive end cannot start");
    snap.transport->state=Tr::playing;
    expect(!ui.refresh(snap) && ui.notice()==a::Notice::playing && ui.command(Op::pause) && !ui.command(Op::seekBegin) &&
           !ui.command(Op::play),"playing branch permits only pause (outside flow host stops at end)");
    snap.transport->state=Tr::ready;
    snap.playhead=base+5;
    expect(!ui.refresh(snap) && ui.command(Op::play)->observedPlayhead==base+5,"pause did not rewind/ripple");
    snap.window.editor.media++;
    expect(ui.refresh(snap)==first && first->stop.stop_requested() && !ui.busy() && !ui.command(Op::play) &&
           ui.notice()==changed,"same geometry but changed exact media retires old transport");
    expect(!ui.complete(*first,preview).stage,"queued old completion cannot install");

    auto second=ui.begin();
    expect(second && second->request>first->request && (*second!=*first) && !second->stop.stop_requested(),"new authority is not old token");
    auto newer=w::preview(second->window,now,second->stop);
    auto badHeader=newer;badHeader.rendered.wav[24]=0;
    expect(!ui.complete(*second,badHeader).stage && second->stop.stop_requested() && ui.notice()==unavailable,
           "different sample-rate header rejected");
    auto third=ui.begin();
    expect(third && ui.complete(*third,newer).stage,"valid retry only on another explicit request");
    snap.transport=a::Transport{*second,a::TransportState::ready};
    expect(!ui.refresh(snap) && !ui.command(Op::play),"wrong token never authorizes playback");
    snap.transport=a::Transport{*third,a::TransportState::playing};
    expect(ui.refresh(snap)==third && third->stop.stop_requested() && ui.notice()==transportRejected,
           "staging must be silent");
    auto fourth=ui.begin();
    expect(fourth && ui.complete(*fourth,newer).stage && !ui.command(Op::play),"new stage explicit only");
    snap.transport=a::Transport{*fourth,a::TransportState::rejected};
    expect(ui.refresh(snap)==fourth && fourth->stop.stop_requested() && ui.notice()==transportRejected,"negative staging ack is not playable");

    auto fifth=ui.begin();
    expect(fifth && ui.cancel()==fifth && fifth->stop.stop_requested() && ui.notice()==cancelled,"cancel revokes job before completion");
    expect(!ui.complete(*fifth,newer).stage && !ui.command(Op::play),"late result after explicit cancel ignored");
    snap.transport.reset();
    auto sixth=ui.begin();
    expect(sixth && ui.complete(*sixth,newer).stage,"accept valid render before owner changes");
    snap.window.selection++;
    expect(ui.refresh(snap)==sixth && sixth->stop.stop_requested() && !ui.busy(),"new explicit selection retires pending stage");
    snap.window.extent={0,48000ull*181};
    expect(!ui.refresh(snap) && !ui.begin(),"overlong window cannot render");
    snap.window.extent={base+12,base};
    expect(!ui.refresh(snap) && !ui.begin(),"reversed selection cannot render");
    snap.window.extent={base,base+12};
    snap.rate=96000;
    expect(!ui.refresh(snap) && !ui.begin(),"unverified rate not playable");
    snap.rate=48000;
    std::optional<a::Ticket> dying;
    {
        a::State again;
        expect(!again.refresh(snap) && (dying=again.begin()) && !dying->stop.stop_requested(),"new model request");
    }
    expect(dying && dying->stop.stop_requested(),"model destructor cancels in-flight render");
    std::printf("PASS %u selected-window audition intent checks\n",checks);
}
