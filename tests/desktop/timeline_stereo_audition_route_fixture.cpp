// SPDX-License-Identifier: MIT
// Actual Workbench owner and stereo packet, synthetic output-only driver.
#include "apps/desktop/timeline_stereo_audition_route.hpp"
#include <cstdio>
#include <cstdlib>
#include <latch>
#include <thread>

namespace r=voxgleam::desktop::timeline_stereo_audition_route;
namespace o=r::owner;
namespace a=o::a;
namespace w=o::wet;
namespace t=voxgleam::timeline;
constexpr t::Frame base=(1ull<<55)+99;
unsigned checks{};
void expect(bool yes,const char* why) {
    ++checks;if(!yes){std::fprintf(stderr,"FAIL %s\n",why);std::exit(1);}
}
struct Harness {
    const t::SourceStamp stamp{3,88,48000,97,18};
    const t::Editor editor=*t::Editor::create(48000,std::array{
        t::Clip{9,stamp,{2,6},base+1},t::Clip{10,stamp,{1,3},base+7}},std::array{stamp});
    const w::Window window{{{6},29,1,31},42,33,{base,base+10}};
    std::stop_source endpointLife,graphLife,wetLife;
    o::Output chosen{17,20,25,48000,endpointLife.get_token()};
    r::Graph graph{14,35,42,graphLife.get_token()};
    const r::endpoints::Endpoint endpoint{"exact.stereo",20,"Speakers",{1,0},{2,9},
                                           r::endpoints::Transport::builtIn,48000};
    r::Catalog currentGraph{graph,17,{true,{endpoint}},r::Reviewed{graph,chosen,endpoint}};
    r::SharedTimelineCursor shared{base-1};
    r::Route::Cookie driver,previous;
    unsigned opens{},drains{};
    bool openOk=true,drainOk=true,visible=true,changeDuringOpen=false;
    r::Route route{shared,{
        [this]{return currentGraph;},
        [this](const auto& selected,const auto& callback){
            expect(!driver && selected.endpoint==endpoint && selected.output==chosen &&
                   selected.authority==graph,"open exact reviewed listed stereo endpoint and graph");
            ++opens;driver=callback;
            std::array l{9.f},r{8.f};
            const auto early=driver->render(l,r,48000);
            expect(early.disposition==r::SubmitBlock::drop&&l[0]==9.f&&r[0]==8.f,
                   "backend's early callback before start acceptance is silent/inert");
            if(changeDuringOpen)++currentGraph.authority.session;
            return openOk;
        },
        [this](const auto& selected,const auto& callback){
            expect(selected.endpoint==endpoint && callback==driver,"drain exactly the driver which got cookie");
            ++drains;
            if(!drainOk)return false;
            previous=driver;driver.reset();return true;
        }
    }};
    [[nodiscard]] w::Observation native() const {
        return {window,&editor,{{{stamp,51},[](t::Frame at,auto l,auto r,auto) {
            for(std::size_t i=0;i<l.size();++i) {
                l[i]=float(at+i)/8.f;r[i]=-float(at+i)/16.f;
            }
            return l.size();
        }}}};
    }
    o::Owner host{{
        [this] {
            return o::Live{{window,48000,shared.current(),{}},
                           route.invalidated()?std::nullopt:std::optional{chosen},visible};
        },
        [this](const auto& selected,std::stop_token stop) {
            return w::preview(selected,[this]{return native();},stop);
        },
        [this](const auto& authority,std::stop_token stop)->std::optional<o::SourceWitness> {
            if(!authority.current(native()) || stop.stop_requested())return {};
            return o::SourceWitness{{{stamp,51},wetLife.get_token()}};
        },
        [this](const auto& t,r::Frame seen,r::Frame target) {
            return t.window==window && !t.stop.stop_requested() && shared.seek(seen,target);
        },
        [this](const auto& play){return route.begin(play);},
        [this](const auto& play){return route.close(play);}
    }};
    a::State ui;
    void refresh() {
        host.service();
        if(const auto cancelled=ui.refresh(host.projection()))host.discard(*cancelled);
    }
    void stage() {
        refresh();
        const auto t=ui.begin();expect(bool(t),"explicit Prepare issues distinct ticket");
        auto rendered=host.render(*t);expect(rendered.status==w::Status::ready,"combined offline worker rendered");
        expect(ui.complete(*t,rendered).stage,"UI accepts exact rendered header");
        host.stage(*t,std::move(rendered));refresh();
        expect(ui.notice()==a::Notice::ready,"pure silent stage acknowledged by actual Workbench owner");
    }
    [[nodiscard]] bool gesture(a::Operation op) {
        refresh();
        const auto action=ui.issue(op);expect(bool(action),"real control model issues gesture");
        const auto accepted=host.command(*action);refresh();return accepted;
    }
    void cancel() {
        if(const auto t=ui.cancel())host.discard(*t);
        refresh();
    }
    [[nodiscard]] bool seek(){return gesture(a::Operation::seekBegin);}
    [[nodiscard]] bool play(){return gesture(a::Operation::play);}
};

int main() {
    Harness exact;
    exact.stage();
    expect(exact.opens==0&&!exact.route.occupied()&&exact.shared.current()==base-1,"Prepare and stage never open a route");
    expect(exact.seek()&&exact.shared.current()==base&&exact.opens==0,"explicit seek moves only common cursor");
    expect(exact.play()&&exact.opens==1&&exact.route.occupied()&&exact.driver,"explicit approved Play only opens exact stereo driver");
    expect(!exact.shared.seek(base,base+8),"outside owner cannot seek through an active callback cell");
    std::array firstL{9.f,9.f,9.f,9.f},firstR{8.f,8.f,8.f,8.f};
    auto reply=exact.driver->render(firstL,firstR,48000);
    expect(reply.disposition==r::SubmitBlock::audio&&exact.driver->maySubmit()&&reply.committed==4&&
           firstL==std::array{0.f,.25f,.375f,.5f}&&firstR==std::array{0.f,-.125f,-.1875f,-.25f}&&
           exact.shared.current()==base+4,"true stereo first callback, gap preserved and exact shared absolute advance");
    std::array<float,8> lastL{},lastR{};
    std::ranges::fill(lastL,9.f);std::ranges::fill(lastR,8.f);
    reply=exact.driver->render(lastL,lastR,48000);
    expect(reply.disposition==r::SubmitBlock::audio&&reply.committed==6&&
           lastL==std::array{.625f,0.f,0.f,.125f,.25f,0.f,0.f,0.f}&&
           lastR==std::array{-.3125f,0.f,0.f,-.0625f,-.125f,0.f,0.f,0.f}&&
           exact.shared.current()==base+10,"exclusive end commits only valid frames and zeroes tail");
    expect(exact.driver->render(lastL,lastR,48000).disposition==r::SubmitBlock::drop,"no repeat at EOF");
    exact.refresh();
    expect(exact.drains==1&&!exact.driver&&!exact.route.occupied()&&exact.opens==1&&
           exact.shared.current()==base+10&&!exact.ui.command(a::Operation::play),
           "positive drain freezes authoritative absolute playhead, never rewinds");
    const auto retired=exact.previous;
    expect(exact.seek()&&exact.play()&&exact.opens==2,"only fresh Seek + Play can start again");
    retired->revoke();
    expect(retired->render(firstL,firstR,48000).disposition==r::SubmitBlock::drop&&
           exact.driver->render(firstL,firstR,48000).committed==4&&exact.shared.current()==base+4,
           "old callback cannot emit or revoke/move the new route");
    exact.cancel();

    Harness notReviewed;
    notReviewed.currentGraph.reviewed.reset();
    notReviewed.stage();
    expect(notReviewed.seek()&&!notReviewed.play()&&notReviewed.opens==0&&notReviewed.drains==0,
           "missing explicit review never opens or falls back");
    Harness wrong;
    wrong.currentGraph.listed.rows.front().uid="same.label.replacement";
    wrong.stage();
    expect(wrong.seek()&&!wrong.play()&&wrong.opens==0&&wrong.drains==0,
           "same label/object with different listed identity cannot open");
    Harness graph;
    ++graph.currentGraph.authority.session;
    graph.stage();
    expect(graph.seek()&&!graph.play()&&graph.opens==0,"old graph/session choice cannot be rebound");
    Harness changed;
    changed.changeDuringOpen=true;changed.stage();
    expect(changed.seek()&&!changed.play()&&changed.opens==1&&changed.drains==1&&!changed.driver&&
           changed.shared.current()==base,"graph replacement during start stays silent and exact-drains");

    Harness race;
    race.stage();expect(race.seek()&&race.play(),"synthetic callback available");
    auto active=race.driver;
    std::array<float,4> raceL{},raceR{};
    std::latch filled(1),allowCommit(1);
    r::Rendered dropped;
    std::jthread callback([&] {
        dropped=active->renderAtCommit(raceL,raceR,48000,[&]() noexcept {
            filled.count_down();allowCommit.wait();
        });
    });
    filled.wait();
    race.wetLife.request_stop(); // independent exact Wet lease; same route/cursor/window
    allowCommit.count_down();callback.join();
    expect(dropped.disposition==r::SubmitBlock::drop&&!dropped.committed&&raceL==std::array<float,4>{}&&
           raceR==std::array<float,4>{}&&race.shared.current()==base,
           "threaded Wet revocation between fill and final CAS discards packet and cursor");
    race.refresh();
    expect(race.drains==1&&!race.driver&&!race.route.occupied(),"authoritative owner closes stale exact source");

    Harness gateway;
    gateway.stage();expect(gateway.seek()&&gateway.play(),"exact graph route ready");
    const auto oldGraph=gateway.driver;
    std::array gl{2.f},gr{3.f};
    expect(oldGraph->render(gl,gr,48000).committed==1&&oldGraph->maySubmit()&&gateway.shared.current()==base+1,
           "commit and external submit gate agree for still-current graph");
    gateway.graphLife.request_stop();
    expect(!oldGraph->maySubmit()&&gateway.route.invalidated()&&gateway.shared.current()==base+1,
           "graph revoke between commit and submission prevents old output without rewinding");
    gateway.refresh();
    expect(gateway.drains==1&&!gateway.route.occupied(),"revoked graph projects unavailable and closes exact route");

    Harness drain;
    drain.openOk=false;drain.drainOk=false;drain.stage();
    expect(drain.seek()&&!drain.play()&&drain.opens==1&&drain.drains==1&&drain.driver&&drain.route.occupied(),
           "partially opened failed start remains quarantined until positive drain");
    std::array ql{2.f},qr{3.f};
    expect(drain.driver->render(ql,qr,48000).disposition==r::SubmitBlock::drop&&ql[0]==2.f&&qr[0]==3.f&&
           drain.shared.current()==base&&!drain.shared.seek(base,base+7),"quarantined callback inert and cell still reserved");
    drain.cancel();drain.refresh();
    expect(drain.opens==1&&drain.drains==1&&!drain.host.retryClose()&&drain.drains==2,
           "no auto-open or auto-drain retry; explicit failure keeps quarantine");
    drain.drainOk=true;
    expect(drain.host.retryClose()&&drain.drains==3&&!drain.driver&&!drain.route.occupied()&&
           drain.shared.current()==base&&drain.opens==1,"explicit positive drain releases retained route without changing cursor");
    std::printf("PASS %u explicit stereo audition route checks\n",checks);
}
