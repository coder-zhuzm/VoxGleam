// SPDX-License-Identifier: MIT
// Real serial session, Owner, selection renderer and callback route. No native
// adapter, file operations, UI, devices, process slot or production wiring.
#include "apps/desktop/timeline_workbench_native_media.hpp"
#include <cstdlib>
#include <iostream>
#include <latch>
#include <thread>

namespace s=voxgleam::desktop::timeline_workbench_audition_session;
namespace r=s::r;
namespace w=s::w;
namespace a=s::a;
namespace o=s::o;
namespace t=voxgleam::timeline;
namespace {
constexpr t::Frame first=(1ull<<54)+139;
unsigned checks{};
void expect(bool ok,const char* label) {
    ++checks;if(!ok){std::cerr<<"FAIL timeline session: "<<label<<'\n';std::exit(1);}
}
struct Fixture {
    const t::SourceStamp take{5,6,48000,31,17};
    t::Editor editor=*t::Editor::create(48000,std::array{t::Clip{8,take,{2,12},first}},std::array{take});
    s::Project project{{{6},19,1,8},21,48000,{first,first+10}};
    std::stop_source wet,output,graphLife;
    const o::Output port{82,83,84,48000,output.get_token()};
    const r::Graph graph{41,43,21,graphLife.get_token()};
    const r::endpoints::Endpoint endpoint{"exact.synthetic",83,"Output only",{},{2,4},
                                           r::endpoints::Transport::builtIn,48000};
    std::atomic<unsigned> fences{};
    unsigned reads{},opens{},closes{},proofs{};
    bool closeOk=true,allowOutput=true;
    r::Route::Cookie held;
    const r::SharedTimelineCursor* shared{};
    std::shared_ptr<s::Session> session;
    std::shared_ptr<o::Owner> owner;
    a::State buttons;
    Fixture() {
        session=s::Session::make({{project.view.project,project.owner},first+9,[this]{return project;},
            {[this](const w::Window& win,const s::WindowNow& current,std::stop_token stop) {
                 return w::preview(win,[&]{return media(current);},stop);
             },
             [this](const w::Authority& proof,const s::WindowNow& current,std::stop_token stop)
                     ->std::optional<o::SourceWitness> {
                 ++proofs;
                 if(stop.stop_requested() || !proof.current(media(current)))return {};
                 return o::SourceWitness{{{take,88},wet.get_token()}};
             }},
            [this](r::SharedTimelineCursor& cursor) {
                shared=&cursor;
                auto route=std::make_shared<r::Route>(cursor,r::Route::Ports{
                    [this]{return r::Catalog{graph,82,{true,{endpoint}},r::Reviewed{graph,port,endpoint}};},
                    [this](const r::Reviewed& exact,const r::Route::Cookie& callback) {
                        expect(!held && exact.endpoint==endpoint && exact.output==port,"exact synthetic driver only");
                        held=callback;++opens;return true;
                    },
                    [this](const r::Reviewed& exact,const r::Route::Cookie& callback) {
                        expect(exact.endpoint==endpoint && callback==held && !callback->maySubmit(),"only exact fenced driver drains");
                        ++closes;
                        if(!closeOk)return false;
                        held.reset();return true;
                    }
                });
                return s::TransportPorts{
                    [this,route]()->std::optional<o::Output>{
                        if(!allowOutput || route->invalidated())return {};
                        return port;
                    },
                    [route](const auto& p){return route->begin(p);},
                    [route](const auto& p){return route->close(p);},
                    [this]{++fences;if(held)held->revoke();},
                    [route]{return route->occupied();}
                };
            }});
        expect(bool(session),"explicit project authority and inert transport create seam");
        owner=session->auditionOwner();expect(bool(owner),"alias retains actual session");
    }
    [[nodiscard]] w::Observation media(const s::WindowNow& current) {
        const auto exact=current();
        if(!exact || exact->editor!=project.view || wet.stop_requested())return {};
        return {*exact,&editor,{{{take,88},[this](auto at,auto l,auto r,std::stop_token stop) {
            if(stop.stop_requested() || wet.stop_requested())return std::size_t{};
            ++reads;
            for(std::size_t i=0;i<l.size();++i){l[i]=float(at+i+1)/16.f;r[i]=-l[i]*.5f;}
            return l.size();
        }}}};
    }
    void paint() {
        session->service();
        if(auto retired=buttons.refresh(owner->projection()))owner->discard(*retired);
    }
    [[nodiscard]] a::Ticket begin() {
        paint();const auto ticket=buttons.begin();expect(bool(ticket),"explicit prepare request");
        return *ticket;
    }
    [[nodiscard]] a::Ticket stage() {
        const auto ticket=begin();
        auto preview=owner->render(ticket);
        expect(preview.status==w::Status::ready && buttons.complete(ticket,preview).stage,"exact active window renders silently");
        owner->stage(ticket,std::move(preview));paint();
        expect(buttons.notice()==a::Notice::ready,"exact selected window staged");
        return ticket;
    }
    [[nodiscard]] a::Command issue(a::Operation command) {
        paint();const auto intent=buttons.issue(command);expect(bool(intent),"explicit gesture from active projection");
        return *intent;
    }
};
}
int main() {
    Fixture f;
    expect(!f.session->enter(false) && !f.session->choose({f.project,{first,first+4},1}) &&
           !f.owner->projection().window.owner && !f.opens && !f.reads,"no audition or output before explicit visit");
    expect(f.session->enter(true) && !f.session->enter(true) && !f.opens && !f.reads,
           "single explicit visit without media/device access");
    auto stale=f.project;++stale.view.instance;
    expect(!f.session->choose({stale,{first,first+4},1}) &&
           !f.session->choose({f.project,{first-1,first+4},2}) &&
           !f.session->choose({f.project,{first,first+4},2}),"stale and failed explicit actions cannot be rebounded");
    expect(f.session->choose({f.project,{first+1,first+7},3}) &&
           f.owner->projection().playhead==first+9 && !f.opens,"select absolute range without implicit reposition");
    const auto ticket=f.stage();
    expect(!f.opens && !f.buttons.command(a::Operation::play),"prepared outside-window cursor cannot open route");
    expect(f.owner->command(f.issue(a::Operation::seekBegin)) && !f.opens &&
           f.owner->projection().playhead==first+1,"explicit seek moves one shared absolute cursor only");
    expect(f.owner->command(f.issue(a::Operation::play)) && f.opens==1 && f.held,"explicit Play starts exact synthetic driver");
    std::array l{3.f,3.f},r{4.f,4.f};
    expect(f.held->render(l,r,48000).committed==2 && l==std::array{.25f,.3125f} && r==std::array{-.125f,-.15625f},
           "synthetic stereo samples and same absolute cursor");
    expect(f.owner->command(f.issue(a::Operation::pause)) && f.closes==1 && !f.held &&
           f.owner->projection().playhead==first+3,"explicit Pause preserves sample-exact cursor");
    expect(f.owner->command(f.issue(a::Operation::play)) && f.opens==2 && f.held,"fresh explicit Play at retained frame");
    const auto route=f.held;
    f.session->beforeProjectChange();
    expect(!route->maySubmit() && !f.held && f.closes==2,"host fences old route before any editor mutation");
    const std::array catalog{f.take};
    expect(f.editor.trim(1,8,{first+1,first+8},catalog)==t::Status::ok,"actual owning editor changes off render path");
    ++f.project.view.revision;
    expect(!f.owner->command({ticket,a::Operation::play,first+3,77}) && f.opens==2,
           "old edit cannot reanimate old absolute selection");

    expect(f.session->choose({f.project,{first+1,first+7},4}),"fresh scope selected after edited revision");
    const auto superseded=f.begin();
    auto late=f.owner->render(superseded);
    expect(late.status==w::Status::ready && f.session->choose({f.project,{first+2,first+8},5}),
           "real buffered completion captured before explicit different selection");
    f.owner->stage(superseded,std::move(late));f.paint();
    expect(!f.owner->projection().transport && f.owner->projection().window.extent==w::Range{first+2,first+8} &&
           f.opens==2,"late old buffered preview cannot stage in new range");
    const auto last=f.stage();
    expect(f.owner->command(f.issue(a::Operation::play)) && f.opens==3,"fresh staged selection only");
    auto oldCookie=f.held;
    std::latch entered(1),leave(1);
    r::Rendered packet;
    std::jthread callback([&] {
        packet=oldCookie->renderAtCommit(l,r,48000,[&]() noexcept {entered.count_down();leave.wait();});
    });
    entered.wait();
    const auto frameBefore=f.owner->projection().playhead;
    const auto priorFences=f.fences.load();
    f.session->retireNow(); // synchronous exact cookie fence before the worker can service
    expect(!oldCookie->maySubmit() && !f.owner->projection().window.owner &&
           f.fences.load()>priorFences && f.held,"Back/Close fences first, without starting native Stop from caller");
    leave.count_down();callback.join();
    expect(!packet.committed && l==std::array<float,2>{} && r==std::array<float,2>{} &&
           f.shared->current()==frameBefore,
           "old callback queued before navigation discards samples and commit");
    f.closeOk=false;
    expect(!f.session->settle() && f.held && f.closes==3,"partial close retains exact old route/quarantine");
    expect(!f.session->choose({f.project,{first+2,first+8},6}) &&
           !f.owner->command({last,a::Operation::play,frameBefore,100}) &&
           !f.session->enter(true) && f.opens==3 && f.closes==3,"retired visit cannot select/enter/restart or auto-retry close");
    f.closeOk=true;
    expect(f.session->settle(true) && !f.held && f.closes==4 && f.opens==3,
           "explicit exact positive drain releases finally");
    expect(!oldCookie->maySubmit() && !f.owner->projection().window.owner,"stale cookie remains dead after positive close");

    const auto missing=s::nativeMedia([&]{return s::NativeSources{f.project,&f.editor,{}};});
    const w::Window window{f.project.view,f.project.owner,77,{first+2,first+5}};
    expect(missing.render(window,[&]{return std::optional{window};},{}).status==w::Status::unavailableSource,
           "file-only project metadata cannot mint a native read capability");
    std::cout<<"PASS "<<checks<<" authoritative timeline audition session checks (synthetic output)\n";
}
