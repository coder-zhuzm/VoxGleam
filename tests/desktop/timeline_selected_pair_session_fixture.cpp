// SPDX-License-Identifier: MIT
// Native temporary .vgedits smoke with injected, synthetic approved leases.
#include "apps/desktop/timeline_selected_pair_session.hpp"
#include <cstdlib>
#include <iostream>

#if defined(__APPLE__) || (defined(__linux__) && defined(SYS_renameat2))
namespace ses=voxgleam::desktop::timeline_selected_pair_session;
namespace a=ses::act;
namespace g=ses::g;
namespace r=ses::r;
namespace fs=std::filesystem;
using S=ses::Owner::Install;
int checks{};
void expect(bool yes,const char* msg) {
    if(!yes){std::cerr<<"FAIL "<<msg<<'\n';std::exit(1);}++checks;
}
r::Key key(unsigned seed) {r::Key out{};out.front()=static_cast<std::uint8_t>(seed);return out;}
ses::Owner::Acceptance accepted(g::Scope scope,unsigned take,std::function<bool(std::stop_token)> still) {
    const auto object=[&](unsigned i){return g::Object{key(90),key(take+i),key(take+i+90)};};
    r::Fields seal{scope.project,key(take),1,44100,31,62,{},{}};
    seal.rawPcm[0]=2;seal.wetPcm[0]=3;
    return {{scope,{object(10),object(11),object(12)},scope.chooser,true,true,true},seal,std::move(still)};
}
int main(int argc,char** argv) {
    if(argc!=2||!fs::is_empty(argv[1]))return 2;
    auto target=fs::canonical(argv[1])/"owner.vgedits";
    int calls=0; bool retained=true;
    const auto active=[&](std::stop_token stop){++calls;return retained&&!stop.stop_requested();};
    ses::Owner first(key(1),10);
    expect(first.live() && first.snapshot().confirmed==0 && !first.newFromOnlySource() && calls==0,"mount is inert");
    expect(!first.scope(0),"no chooser with zero lease");
    auto s1=*first.scope(7);
    auto no=accepted(s1,4,active);no.selection.explicitComplete=false;
    expect(first.install(s1,std::move(no))==S::invalid,"cancelled picker not approval");
    auto other=accepted(s1,4,active);++other.selection.handoff;
    expect(first.install(s1,std::move(other))==S::invalid,"different native handoff");
    expect(first.install(s1,accepted(s1,4,active))==S::accepted&&calls==0,"approved proof adoption does not read on UI");
    expect(first.install(s1,accepted(s1,4,active))==S::invalid,"old catalogue generation cannot replay");
    expect(first.snapshot().confirmed==1 && !first.snapshot().view.revision,"media selection never changes draft");
    expect(first.newFromOnlySource() && first.snapshot().clips.size()==1 && !first.newFromOnlySource(),"separate explicit New");
    auto sameScope=*first.scope(8);
    auto mismatched=accepted(sameScope,4,active);mismatched.sealed.rawPcm[0]=5;
    expect(first.install(sameScope,std::move(mismatched))==S::changed,"never substitute another source under same key");
    expect(first.install(sameScope,accepted(sameScope,4,active))==S::duplicate&&first.snapshot().confirmed==1,"renew same lease without duplicates");
    auto extra=*first.scope(9);
    expect(first.install(extra,accepted(extra,5,active))==S::accepted && first.snapshot().confirmed==2,"another explicit choice");
    expect(first.snapshot().clips.front().source.take==1 && calls==0,"another choice keeps first take and draft");
    a::Actions actions;
    using Req=a::s::Request;
    using Outcome=a::s::Status;
    auto seen=first.snapshot().view;
    auto t1=*actions.begin(Req::saveNew,seen);
    auto j1=actions.selected(t1,seen,target);expect(bool(j1),"explicit file chooser gets pin");
    auto saved=first.storage(t1,std::move(*j1));
    expect(saved.status==Outcome::saved && fs::exists(target) && calls==6,"recheck each prior lease before commit");
    expect(actions.finish(t1,seen),"finish save once");

    auto stalePath=target.parent_path()/"stale.vgedits";
    auto t2=*actions.begin(Req::saveNew,seen);
    auto j2=actions.selected(t2,seen,stalePath);expect(bool(j2),"pin before revocation");
    retained=false;
    auto stopped=first.storage(t2,std::move(*j2));
    expect(stopped.status==Outcome::invalidDocument && !fs::exists(stalePath),"expired exact leases cannot save");
    expect(actions.finish(t2,seen),"show denied attempt without retry");

    auto lifecycle=first.lifetime();first.retire();
    const auto oldScope=extra;
    expect(!first.live() && lifecycle.stop_requested() && !first.scope(10) &&
           first.install(oldScope,accepted(oldScope,4,active))==S::cancelled &&
           !first.snapshot().view.instance,"retired workspace cannot install");
    retained=true;

    ses::Owner fresh(key(1),11);a::Actions reopen;
    auto openSeen=fresh.snapshot().view;
    auto noSources=*reopen.begin(Req::openChosen,openSeen);
    auto pin=reopen.selected(noSources,openSeen,target);expect(bool(pin),"fresh open explicit");
    const auto missing=fresh.storage(noSources,std::move(*pin));
    expect(!missing.editor && missing.document==a::s::d::Error::missingSource &&
           reopen.finish(noSources,openSeen),"same project still needs explicit independently verified media");
    // Select a different valid take first, then the original. Runtime ID is
    // now different than the ID used in the saved editor.
    const auto b=*fresh.scope(1);
    expect(fresh.install(b,accepted(b,5,active))==S::accepted,"second take selected first");
    const auto c=*fresh.scope(2);
    expect(fresh.install(c,accepted(c,4,active))==S::accepted,"saved take explicitly selected in fresh workspace");
    openSeen=fresh.snapshot().view;
    auto t3=*reopen.begin(Req::openChosen,openSeen);
    auto p3=reopen.selected(t3,openSeen,target);expect(bool(p3),"exact reopen pinned");
    auto opened=fresh.storage(t3,std::move(*p3));
    expect(opened.status==Outcome::opened && opened.editor &&
           opened.editor->clips().front().source.take==2 && reopen.finish(t3,openSeen),"rebind exact original to new runtime ID");
    expect(fresh.adopt(openSeen,std::move(*opened.editor)) && fresh.snapshot().view.instance==openSeen.instance+1 &&
           fresh.snapshot().clips.front().sourceRange==voxgleam::timeline::Range{0,62},"install advances editor lifetime");
    auto past=voxgleam::timeline::Editor::create(44100,{},{});
    expect(past && !fresh.adopt(openSeen,std::move(*past)),"old opened result cannot replace latest editor");
    std::cout<<"PASS "<<checks<<" selected pair workspace ownership checks\n";
}
#else
int main(){return 77;}
#endif
