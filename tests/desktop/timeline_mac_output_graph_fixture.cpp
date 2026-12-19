// SPDX-License-Identifier: MIT
// Explicit output chooser/worker/current real route + process slot; no HAL device use.
#include "apps/desktop/timeline_mac_output_graph.hpp"
#include <cstdio>
#include <cstdlib>
#include <thread>

namespace {
namespace g=voxgleam::desktop::timeline_mac_output_graph;
namespace r=g::route;
namespace n=g::native;
namespace b=g::slot;
namespace o=r::owner;
namespace a=o::a;
namespace w=o::wet;
namespace t=voxgleam::timeline;
namespace ep=r::endpoints;
constexpr t::Frame base=(1ull<<54)+53;
const ep::Endpoint builtin{"local.speaker",7,"Speakers",{},{2,2},ep::Transport::builtIn,48000};
const ep::Endpoint headphones{"local.headset",11,"Headphones",{1,4},{2,8},ep::Transport::bluetooth,48000};
const ep::Endpoint interface{"local.usb",13,"Speakers",{2,3},{2,2},ep::Transport::usb,48000};
const ep::Endpoint alternate{"44k.usb",15,"Interface 44k",{},{2,3},ep::Transport::usb,44100};
const ep::Endpoint mic{"hidden.mic",17,"Do not list",{1,1},{},ep::Transport::builtIn,48000};
const ep::Endpoint wide{"8.out",19,"Eight outputs",{1,1},{8,1},ep::Transport::usb,48000};
const ep::Endpoint aggregate{"aggregate",20,"Aggregate",{},{2,1},ep::Transport::aggregate,48000};
unsigned checks{};
void expect(bool yes,const char* why){
    ++checks;
    if(!yes){std::fprintf(stderr,"FAIL %s\n",why);std::exit(1);}
}
struct SdkTrace {
    unsigned begins{},disposes{};
    std::uint32_t lastObject{};
    n::Token token{};
    bool allowDrain=true;
};
struct FakeSdk {
    SdkTrace& t;
    bool observeExactOutput(const ep::Endpoint& e){
        return (e.object==7 || e.object==11 || e.object==13) && e.output.channels==2 && !e.input.channels;
    }
    bool createOutputHAL(){return true;}
    bool disableInputBusOne(){return true;}
    bool enableOutputBusZero(){return true;}
    bool bindOutputObject(std::uint32_t object){t.lastObject=object;return object!=0;}
    bool planarStereo(unsigned rate){return rate==48000;}
    bool installRender(n::Token token){t.token=token;return token!=0;}
    bool initialize(){return true;}
    bool watchExactOutput(const ep::Endpoint& e,n::Token token){return e.object==t.lastObject&&token==t.token;}
    bool verifyOutputUnit(std::uint32_t object,unsigned rate){return object==t.lastObject&&rate==48000;}
    bool startOutput(){++t.begins;return true;}
    bool running(){return true;}
    bool stopOutput(){return true;}
    bool unwatch(){return t.allowDrain;}
    bool uninitialize(){return true;}
    bool removeRender(){return true;}
    bool dispose(){++t.disposes;return true;}
};
struct Harness {
    const t::SourceStamp media{5,6,48000,17,25};
    const t::Editor editor=*t::Editor::create(48000,std::array{t::Clip{4,media,{2,7},base}},std::array{media});
    const w::Window window{{{2},7,1,8},9,10,{base,base+5}};
    std::stop_source live,wet;
    unsigned scans{};
    std::stop_source* stopDuringInventory{};
    ep::Snapshot supplied{true,{builtin,headphones,interface,alternate,mic,wide,aggregate}};
    std::shared_ptr<g::Coordinator> graph=std::make_shared<g::Coordinator>(r::Graph{71,32,9,live.get_token()},48000,
        [this](std::stop_token stop) {
            expect(!stop.stop_requested(),"no canceled scan reaches inventory");
            ++scans;if(stopDuringInventory)stopDuringInventory->request_stop();
            return supplied;
        });
    b::Bridge bridge{graph->graph(),g::processGuard(graph)};
    SdkTrace calls;
    std::shared_ptr<n::Unit<FakeSdk>> nativeUnit=std::make_shared<n::Unit<FakeSdk>>(
        [this]{return std::make_unique<FakeSdk>(FakeSdk{calls});},bridge.acquire());
    r::SharedTimelineCursor cursor{base};
    r::Route route{cursor,g::routePorts(graph,nativeUnit)};
    [[nodiscard]] w::Observation observed()const {
        return {window,&editor,{{{media,51},[](auto,auto l,auto r,auto){
            std::ranges::fill(l,.25f);std::ranges::fill(r,-.125f);return l.size();
        }}}};
    }
    o::Owner workbench{{
        [this]{return o::Live{{window,48000,cursor.current(),{}},
            nativeUnit->invalidated()?std::nullopt:graph->selected(),true};},
        [this](const auto& selection,std::stop_token s){return w::preview(selection,[this]{return observed();},s);},
        [this](const auto& proof,std::stop_token s)->std::optional<o::SourceWitness>{
            if(s.stop_requested()||!proof.current(observed()))return {};
            return o::SourceWitness{{{media,51},wet.get_token()}};
        },
        [this](const auto&,auto old,auto next){return cursor.seek(old,next);},
        [this](const auto& play){return route.begin(play);},
        [this](const auto& play){return route.close(play);}
    }};
    a::State ui;
    void refresh(){
        workbench.service();
        if(auto cancel=ui.refresh(workbench.projection()))workbench.discard(*cancel);
    }
    void prepare(){
        refresh();
        const auto ticket=ui.begin();expect(bool(ticket),"authorized selected Wet window");
        auto result=workbench.render(*ticket);
        expect(ui.complete(*ticket,result).stage,"actual renderer fit for silent stage");
        workbench.stage(*ticket,std::move(result));refresh();
    }
    [[nodiscard]] bool play(){
        auto click=ui.issue(a::Operation::play);expect(bool(click),"explicit Play");
        const auto accepted=workbench.command(*click);refresh();return accepted;
    }
};

}
int main(){
    Harness h;
    std::stop_source expired;expired.request_stop();
    expect(h.graph->review(g::Review::open,false).status==g::MenuStatus::refused&&
           h.graph->review(g::Review::refresh,true).status==g::MenuStatus::refused&&
           h.graph->review(g::Review::open,true,expired.get_token()).status==g::MenuStatus::cancelled&&
           !h.graph->selected()&&h.scans==0&&h.calls.begins==0,"no automatic enumeration, default, or native operation");
    const auto m=h.graph->review(g::Review::open,true);
    expect(m.status==g::MenuStatus::ready&&m.choices.size()==3&&h.scans==1&&
           m.choices[0].name==m.choices[2].name&&!h.graph->selected(),
           "explicit Open lists only eligible stereo speakers/headset/interface; same label not identity");
    expect(h.graph->review(g::Review::open,true).status==g::MenuStatus::refused&&
           !h.graph->choose(m.choices[0].key,false)&&!h.graph->choose({m.generation+1,1},true)&&
           h.scans==1&&!h.graph->selected(),"showing or wrong row can't auto-select");
    std::stop_source ask;
    h.stopDuringInventory=&ask;
    expect(h.graph->review(g::Review::refresh,true,ask.get_token()).status==g::MenuStatus::cancelled&&h.scans==2,
           "in-flight cancel does not apply a new catalogue");
    h.stopDuringInventory=nullptr;
    expect(h.graph->choose(m.choices[0].key,true)&&h.graph->selected()->endpoint==builtin.object&&
           h.graph->catalog().reviewed->endpoint.uid==builtin.uid&&h.calls.begins==0,
           "only exact reviewed selection, no open/autoplay");
    const auto old=*h.graph->selected();
    h.prepare();
    expect(h.calls.begins==0&&h.play()&&h.calls.begins==1&&h.calls.lastObject==builtin.object&&h.scans==2,
           "only actual Play uses exact device and shared ProcessSlot with no inventory call");
    const auto oldNative=h.calls.token;
    const auto newer=h.graph->review(g::Review::open,true);
    expect(newer.choices.size()==3&&h.graph->selected()==old&&h.calls.begins==1&&n::CallbackRegistry::current(oldNative),
           "explicit refreshed matching row preserves existing reviewed grant without recreating route");
    h.calls.allowDrain=false;
    expect(h.graph->choose(newer.choices[2].key,true)&&h.graph->selected()->endpoint==interface.object&&
           old.lifetime.stop_requested()&&h.calls.begins==1,
           "same-label distinct USB chosen only by exact row; old grant revoked before mutation, no open");
    std::array beforeL{9.f},beforeR{9.f};
    expect(n::CallbackRegistry::deliver(oldNative,{beforeL.data(),beforeR.data(),4,4,1}).disposition==n::SubmitBlock::silence&&
           beforeL[0]==0.f&&beforeR[0]==0.f&&h.cursor.current()==base,"old admitted SDK callback silenced synchronously at replacement");
    h.refresh();
    expect(h.nativeUnit->occupied()&&h.route.occupied()&&h.calls.disposes==0&&h.calls.begins==1,
           "failed old drain quarantines exact native and no new route opens");
    h.calls.allowDrain=true;
    expect(h.workbench.retryClose()&&!h.nativeUnit->occupied()&&h.calls.disposes==1,
           "only positive explicit drain enables later Play");
    h.prepare();
    expect(h.play()&&h.calls.begins==2&&h.calls.lastObject==interface.object,"new explicit Play uses selected USB, not default or previous");
    const auto oldUsb=h.calls.token;
    std::jthread seal([&]{h.graph->sealForEdit();});seal.join();
    expect(!h.graph->selected()&&!h.graph->resumeAfterEdit()&&h.calls.disposes==1,
           "cross-thread edit seal blocks selection and new Begin without executing HAL");
    expect(n::CallbackRegistry::deliver(oldUsb,{beforeL.data(),beforeR.data(),4,4,1}).disposition==n::SubmitBlock::silence&&
           h.cursor.current()==base,"edit fence silences exact callback before serial drain");
    h.refresh();expect(h.calls.disposes==2&&h.graph->resumeAfterEdit()&&h.graph->selected()->endpoint==interface.object&&
                        h.calls.begins==2,"resume only after exact drain; same selected output but never autoplays");
    h.graph->sealForEdit();h.refresh();
    expect(!h.graph->catalog().reviewed&&!h.graph->selected()&&h.graph->resumeAfterEdit(),
           "a fence before any callback also blocks queued starts until explicit worker resume");
    h.prepare();expect(h.play()&&h.calls.begins==3,"fresh explicit Play after owner resume");
    h.live.request_stop(); // real caller graph dies independently
    h.refresh();
    expect(!h.graph->graph().alive()&&!h.nativeUnit->occupied()&&h.calls.disposes==3&&h.scans==3&&
           h.graph->review(g::Review::open,true).status==g::MenuStatus::refused,"upstream graph expires whole visit and exact route");

    Harness change;
    auto found=change.graph->review(g::Review::open,true);
    expect(change.graph->choose(found.choices[1].key,true),"headphones can be explicitly chosen");
    auto previous=change.graph->selected();
    auto unrelated=interface;unrelated.uid=headphones.uid; // duplicate UID must not grant either row
    change.supplied.rows={builtin,headphones,unrelated,mic};
    found=change.graph->review(g::Review::open,true);
    expect(found.choices.size()==1&&!change.graph->selected()&&previous->lifetime.stop_requested()&&
           !change.calls.begins,"ambiguous replacement invalidates previous grant without default selection");
    change.graph->projectRate(44100);change.supplied.rows={builtin,alternate};
    const auto only=change.graph->review(g::Review::open,true);
    expect(only.choices.size()==1&&only.choices[0].rate==44100&&!change.graph->selected()&&
           !change.graph->choose(found.choices[0].key,true),"rate change retires old menu and never guesses the correct row");
    expect(change.graph->choose(only.choices[0].key,true)&&change.graph->selected()->endpoint==15&&
           change.calls.begins==0,"explicit 44.1 kHz choice alone does not open or play");
    std::printf("PASS %u explicit Mac output chooser/graph checks (fake inventory and SDK)\n",checks);
}
