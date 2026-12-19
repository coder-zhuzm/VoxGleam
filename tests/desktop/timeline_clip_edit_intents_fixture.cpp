// SPDX-License-Identifier: MIT
// Compile: C++20 -I. -Icore/dsp/include. The fixture touches no file or device.
#include "apps/desktop/timeline_clip_edit_intents.hpp"
#include <cstdlib>
#include <iostream>
#include <string>

namespace t=voxgleam::timeline;
namespace e=voxgleam::desktop::timeline_clip_edit;
namespace {
unsigned checks{};
void expect(bool ok,const char* reason) {
    ++checks;
    if(!ok){std::cerr<<"FAIL "<<reason<<'\n';std::exit(1);}
}
}
int main() {
    using C=e::Command;
    using S=t::Status;
    const t::SourceStamp a{1,100,48000,20,96},b{2,200,48000,410,64};
    std::array live{a,b};
    const auto near=t::maxFrame-64;
    const std::array original{t::Clip{51,a,{3,13},near},t::Clip{52,b,{7,18},near+11}};
    auto editor=t::Editor::create(48000,original,live);
    expect(bool(editor),"fixture");
    e::View view{{1},33,1,5};
    auto snapshot=[&](bool ready=true) {
        return e::Snapshot{view,editor->rate(),ready,bool(editor->undoDepth()),
                          {editor->clips().begin(),editor->clips().end()},97};
    };
    auto apply=[&](const e::Intent& i){
        const auto result=e::applyChecked(i,view,97,*editor,live);
        if(result==S::ok)view.revision=editor->revision();
        return result;
    };
    const auto txt=[](t::Frame n){return std::to_string(n);};

    expect(e::frame("0")==0 && e::frame("0002")==2 && e::frame(txt(t::maxFrame))==t::maxFrame,"exact 64-bit parser");
    for(auto invalid:{"","-1","+1"," 3","3 ","1e2","1.0","18446744073709551616","999999999999999999999","１２"})
        expect(!e::frame(invalid),"reject ambiguous/overflow text");
    expect(!e::frame(std::string_view("1\0",2)),"not NUL-terminated coercion");
    for(auto wrong:{near,near+10,near+11,t::maxFrame})
        expect(!e::makeIntent(snapshot(),C::split,51,txt(wrong)),"split strictly interior");
    expect(!e::makeIntent(snapshot(),C::trim,51,txt(near),txt(near+10)),"unchanged trim disabled");
    expect(!e::makeIntent(snapshot(),C::trim,51,txt(near-1),txt(near+1)),"cannot extend left");
    expect(!e::makeIntent(snapshot(),C::trim,51,txt(near+8),txt(near+11)),"cannot extend right");
    expect(!e::makeIntent(snapshot(),C::trim,51,txt(near+7),txt(near+7)),"cannot trim to empty");
    expect(!e::makeIntent(snapshot(),C::split,51,"1.23") &&
           !e::makeIntent(snapshot(),C::split,0,txt(near+3)) &&
           !e::makeIntent(snapshot(),C::split,51,txt(near+3),"9"),"no implicit clip, seconds or hidden extra argument");
    expect(!e::makeIntent(snapshot(false),C::split,51,txt(near+3)) &&
           !e::makeIntent(snapshot(),C::undo),"readiness and no undo default");
    auto bad=snapshot();
    bad.clips[0].timelineBegin=t::maxFrame-2;
    expect(!e::makeIntent(bad,C::split,51,txt(t::maxFrame-1)),"overflow placement rejected");
    bad=snapshot();bad.view.project={};
    expect(!e::makeIntent(bad,C::split,51,txt(near+3)),"no project scope");
    bad=snapshot();bad.rate=0;
    expect(!e::makeIntent(bad,C::split,51,txt(near+3)),"no rate");

    auto prior=snapshot();
    auto split=e::makeIntent(prior,C::split,51,txt(near+4));
    expect(split && split->view==view && split->at==near+4,"intents retain selection epoch and exact timeline frame");
    auto touched=*split;++touched.owner;
    expect(apply(touched)==S::staleRevision,"old workspace owner rejected at equal editor scope");
    touched=*split;++touched.view.instance;
    expect(apply(touched)==S::staleRevision,"old owner rejected even identical editor revision");
    touched=*split;++touched.view.media;
    expect(apply(touched)==S::staleRevision,"different media generation rejected");
    touched=*split;touched.view.project[0]^=1;
    expect(apply(touched)==S::staleRevision,"different project rejected");
    touched=*split;touched.keep={1,2};
    expect(apply(touched)==S::invalidLayout,"split cannot include covert trim");
    ++live[0].revision;
    expect(apply(*split)==S::sourceUnavailable,"same live take id with replaced source fails closed");
    live[0]=a;
    expect(std::ranges::equal(editor->clips(),original)&&editor->undoDepth()==0,"rejects leave edits and revision untouched");

    expect(apply(*split)==S::ok && view.revision==2 && editor->clips().size()==3,"split applied exactly once");
    expect(apply(*split)==S::staleRevision,"same gesture cannot replay");
    const auto left=editor->locate(near+3,live),right=editor->locate(near+4,live);
    expect(left&&right&&left->relativeFrame==6&&right->relativeFrame==7&&right->clip==53,"split seam keeps exact frames");
    auto trim=e::makeIntent(snapshot(),C::trim,53,txt(near+5),txt(near+9));
    expect(trim&&apply(*trim)==S::ok&&view.revision==3&&editor->clips().back()==original[1],"trim does not move neighbor");
    expect(!editor->locate(near+4,live)&&!editor->locate(near+9,live)&&!editor->locate(near+10,live)&&
           editor->locate(near+5,live)->relativeFrame==8,"trim gaps remain silent, no ripple");
    auto undo=e::makeIntent(snapshot(),C::undo);
    expect(undo&&apply(*undo)==S::ok&&view.revision==4,"undo trim");
    expect(apply(*undo)==S::staleRevision,"old undo cannot hit next history entry");
    undo=e::makeIntent(snapshot(),C::undo);
    expect(undo&&apply(*undo)==S::ok&&view.revision==5&&std::ranges::equal(editor->clips(),original),
           "undo split and retain original edit layout");
    expect(!e::makeIntent(snapshot(),C::undo),"no undo after history exhausted");
    std::cout<<"timeline clip intents: "<<checks<<" checks passed\n";
}
