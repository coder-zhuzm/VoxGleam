// SPDX-License-Identifier: MIT
// Real model/registry composition. Only synthetic private temp directories.
#include "apps/desktop/mac_capture_project_selection.hpp"
#include <cstdlib>
#include <iostream>
namespace p=voxgleam::desktop::mac_capture_project_selection;
namespace b=p::boot;
namespace fs=std::filesystem;
int n{};
void good(bool condition,const char* why){if(!condition){std::cerr<<"FAIL "<<why<<'\n';std::exit(1);}++n;}
b::r::Key tag(unsigned value){b::r::Key k{};k[0]=static_cast<std::uint8_t>(value);return k;}
int main(int argc,char** argv){
    if(argc!=2||!fs::is_empty(argv[1]))return 2;
    const b::fd::Fd root(::open(fs::canonical(argv[1]).c_str(),b::detail::dirFlags));
    const auto fixture=b::runAct(root.get(),b::Action::createNew);
    good(fixture.project.has_value(),"bootstrap only as independent fixture setup");
    const auto existing=b::runAct(root.get(),b::Action::openExisting);
    good(existing.project && existing.project->key==fixture.project->key,"same exact workbench project after open");
    p::Owner owner;
    const auto no=tag(0), volume=tag(5);
    auto issued=0u;
    const auto next=[&] {return std::optional{tag(20+(++issued))};};
    good(!owner.begin(true)&&!owner.issue(1,volume,next)&&!issued,"construction inert");
    good(owner.enter() && !owner.begin(false) && !owner.ready(),"enter is not project approval");
    const auto a=*owner.begin(true);
    good(!owner.begin(true)&&!owner.approve(a,true)&&!owner.issue(1,volume,next),"opening neither confirms nor starts");
    good(owner.reviewed(a,existing.project)&&owner.shownId()&&*owner.shownId()==existing.project->key,"exact existing identity displayed");
    good(!owner.approve(a,false)&&!owner.issue(1,volume,next)&&!issued,"shown identity never implies consent");
    owner.discard();
    good(!owner.approve(a,true)&&!owner.reviewed(a,existing.project)&&!owner.ready(),"rejected stale confirmation");
    const auto raised=*owner.begin(true);
    good(owner.reviewed(raised,existing.project)&&owner.approve(raised,true)&&!owner.approve(raised,true),"one current explicit consent");
    auto first=owner.issue(2,volume,next);
    good(first && first->current() && first->take==tag(21) && first->project==existing.project->key &&
         first->incarnation==1&&first->volume==volume&&first->independent==existing.project->catalog,"exact recording context");
    good(!owner.issue(2,volume,next)&&!owner.issue(1,volume,next)&&issued==1&&first->current(),"stale repeated Record cannot mint new context");
    good(!owner.issue(3,no,next)&&!first->current()&&!owner.issue(3,volume,next)&&issued==1,"new failed volume still retires older context");
    auto second=owner.issue(4,volume,next);
    good(second&&second->take!=first->take&&second->current(),"next exact intent gets fresh take");
    good(!owner.issue(5,volume,[&]{return std::optional{first->take};})&&!second->current(),"caller entropy duplicate never reused");
    owner.leave();
    good(!owner.ready()&&!owner.issue(6,volume,next)&&!owner.approve(raised,true),"leave revokes pending and current grant");
    good(owner.enter()&&!owner.approve(raised,true),"old capture visit cannot authorize later view");
    const auto third=*owner.begin(true);
    good(third!=raised&&owner.reviewed(third,existing.project)&&owner.approve(third,true),"explicit new visit");
    auto retained=owner.issue(8,volume,next);
    good(retained&&retained->current(),"lease alive for exact closure");
    owner.settled();
    good(!retained->current() && owner.ready(),"native close or abort revokes its take but retains chosen project");
    auto final=owner.issue(9,volume,next);
    good(final && final->current(),"a later explicit intent after native settlement needs a fresh take");
    owner.leave();
    good(!final->current(),"retire invalidates context retained independently by native closure");
    std::cout<<"PASS "<<n<<" linked capture project ownership checks\n";
}
