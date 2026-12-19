// SPDX-License-Identifier: MIT
// C++20 -pthread -I. -Icore/dsp/include, one empty private scratch directory.
#include "apps/desktop/timeline_selected_pair_session.hpp"
#include <cstdlib>
#include <future>
#include <iostream>
#include <thread>

#if defined(__APPLE__) || (defined(__linux__) && defined(SYS_renameat2))
namespace s=voxgleam::desktop::timeline_selected_pair_session;
namespace e=s::edit;
namespace t=voxgleam::timeline;
namespace fs=std::filesystem;
using Status=t::Status;
using Command=e::Command;
using Install=s::Owner::Install;

namespace {
unsigned checks{};
void expect(bool ok,const char* why) {
    ++checks;
    if(!ok){std::cerr<<"FAIL "<<why<<'\n';std::exit(1);}
}
s::r::Key key(std::uint8_t n) {s::r::Key result{};result.fill(n);return result;}
s::Owner::Acceptance accept(s::g::Scope scope,s::Owner::AtWorker verify) {
    const auto object=[](std::uint8_t n){return s::g::Object{key(90),key(n),key(n+10)};};
    s::r::Fields seal{scope.project,key(4),1,48000,31,62,{},{}};
    seal.rawPcm[0]=2;seal.wetPcm[0]=3;
    return {{scope,{object(7),object(8),object(9)},scope.chooser,true,true,true},seal,std::move(verify)};
}
e::Snapshot projected(const s::Owner& owner) {
    auto s=owner.snapshot();
    return {s.view,s.rate,owner.live(),s.canUndo,std::move(s.clips),owner.ownerGeneration()};
}
e::Intent command(const s::Owner& o,Command c,t::Id target={},std::string_view at={},std::string_view end={}) {
    const auto intent=e::makeIntent(projected(o),c,target,at,end);
    expect(bool(intent),"construct intent");return *intent;
}
}
int main(int argc,char** argv) {
    if(argc!=2 || !fs::is_empty(argv[1]))return 2;
    const auto directory=fs::canonical(argv[1]);
    const auto ui=std::this_thread::get_id();
    s::Owner owner(key(2),100);
    std::promise<void> checking,release;
    auto unblock=release.get_future().share();
    std::atomic<unsigned> workerCalls{};
    std::atomic<bool> ranOnUi{}, valid{true}, waitOnce{true};
    const auto observe=[&](std::stop_token stop) {
        if(std::this_thread::get_id()==ui)ranOnUi=true;
        ++workerCalls;
        if(waitOnce.exchange(false)){checking.set_value();unblock.wait();}
        return valid && !stop.stop_requested();
    };
    const auto scope=*owner.scope(1);
    expect(owner.install(scope,accept(scope,observe))==Install::accepted && owner.newFromOnlySource() &&
           workerCalls==0,"inert UI project initialization");
    const auto split=command(owner,Command::split,1,"17");
    s::Owner twin(key(2),199);
    const auto twinScope=*twin.scope(1);
    expect(twin.install(twinScope,accept(twinScope,observe))==Install::accepted &&
           twin.newFromOnlySource() && twin.snapshot().view==split.view,"same project and editor scope, different workspace");
    const auto wrongOwner=std::async(std::launch::async,[&]{return twin.editClips(split);}).get();
    expect(wrongOwner==Status::staleRevision && workerCalls==0,"retired owner gesture cannot probe equal-scope new owner");
    auto worker=[&](e::Intent i){return std::async(std::launch::async,[&,i]{return owner.editClips(i);});};
    auto running=worker(split);checking.get_future().wait();
    const auto pendingView=projected(owner);
    expect(pendingView.clips.size()==1 && pendingView.rate==48000 && !pendingView.canUndo &&
           pendingView.view==split.view,"old projection remains readable during worker proof");
    const auto whileBusy=*owner.scope(2);
    expect(owner.install(whileBusy,accept(whileBusy,observe))==Install::busy,"source mutation cannot enter worker commit");
    release.set_value();
    expect(running.get()==Status::ok && owner.snapshot().clips.size()==2 && owner.snapshot().canUndo && !ranOnUi,
           "worker verifies then publishes split");
    const auto used=workerCalls.load();
    expect(worker(split).get()==Status::staleRevision && workerCalls==used,"stale click rejected without even rechecking media");

    const auto trim=command(owner,Command::trim,2,"20","41");
    valid=false;
    expect(worker(trim).get()==Status::sourceUnavailable && projected(owner).view==trim.view,
           "revoked exact source cannot mutate edit state");
    valid=true;
    expect(worker(trim).get()==Status::ok && owner.snapshot().clips[1].sourceRange==t::Range{20,41},
           "trim retained bounds; no ripple");
    const auto undo=command(owner,Command::undo);
    const auto newer=*owner.scope(3);
    expect(owner.install(newer,accept(newer,observe))==Install::duplicate &&
           worker(undo).get()==Status::staleRevision,"renewed selection retires old undo");
    expect(worker(command(owner,Command::undo)).get()==Status::ok &&
           owner.snapshot().clips[1].sourceRange==t::Range{17,62},"current undo restores exact split result");

    namespace a=s::act;
    const auto target=directory/"split.vgedits";
    a::Actions actions;
    auto seen=projected(owner).view;
    auto ticket=actions.begin(a::s::Request::saveNew,seen);
    auto prepared=ticket?actions.selected(*ticket,seen,target):std::optional<a::Work>{};
    expect(bool(prepared),"explicit sidecar save prepared");
    auto saved=std::async(std::launch::async,[&,job=std::move(*prepared)]() mutable {
        return owner.storage(*ticket,std::move(job));
    }).get();
    expect(saved.status==a::s::Status::saved && actions.finish(*ticket,seen) && fs::exists(target) &&
           std::distance(fs::directory_iterator(directory),fs::directory_iterator{})==1 && !ranOnUi,
           "same verified current metadata saved, no extra files or GUI I/O");

    s::Owner fresh(key(2),101);
    const auto select=*fresh.scope(1);
    expect(fresh.install(select,accept(select,observe))==Install::accepted,"new workspace explicit media");
    seen=projected(fresh).view;
    ticket=actions.begin(a::s::Request::openChosen,seen);
    auto reopen=ticket?actions.selected(*ticket,seen,target):std::optional<a::Work>{};
    expect(bool(reopen),"explicit reopen prepared");
    auto loaded=std::async(std::launch::async,[&,job=std::move(*reopen)]() mutable {
        return fresh.storage(*ticket,std::move(job));
    }).get();
    expect(loaded.status==a::s::Status::opened && loaded.editor && actions.finish(*ticket,seen) &&
           fresh.adopt(seen,std::move(*loaded.editor)) && !fresh.snapshot().canUndo &&
           fresh.snapshot().clips[0].sourceRange==t::Range{0,17} &&
           fresh.snapshot().clips[1].sourceRange==t::Range{17,62} && !ranOnUi,
           "exact two-cut layout reopens in fresh editor; undo history is not serialized");

    s::Owner retiring(key(2),102);
    std::promise<void> inFlight;
    const auto choice=*retiring.scope(1);
    expect(retiring.install(choice,accept(choice,[&](std::stop_token stop){
        std::promise<void> stopped;
        std::stop_callback callback(stop,[&]{stopped.set_value();});
        inFlight.set_value();stopped.get_future().wait();return false;
    }))==Install::accepted && retiring.newFromOnlySource(),"separate owner");
    auto queued=command(retiring,Command::split,1,"17");
    auto prior=std::async(std::launch::async,[&]{return retiring.editClips(queued);});
    inFlight.get_future().wait();retiring.retire();
    expect(prior.get()==Status::staleRevision && !retiring.snapshot().view.instance,
           "retirement interrupts worker and suppresses prior editor");
    std::cout<<"PASS "<<checks<<" selected-pair worker edit checks\n";
}
#else
int main(){return 77;}
#endif
