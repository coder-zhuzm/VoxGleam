// SPDX-License-Identifier: MIT
#include "apps/desktop/win_reviewed_pair_presenter.hpp"
#include <cstdlib>
#include <functional>
#include <iostream>

namespace p=desktop::win_reviewed_pair_presenter;
namespace {
unsigned checks{};
void need(bool result,const char* label) {
    if(!result) {std::cerr<<"FAIL "<<label<<'\n';std::exit(1);}
    ++checks;
}
p::Review review(p::Id view=9) {
    return {{17,21,4,view,2,3,11},{5,3,2,48000,2,1},{6,view,{48000,2,3}},
            {view,12,13,14,20,{1,2,3},L"explicit-take"}};
}
struct Provider final:p::Port {
    unsigned observed{},submitted{},revoked{};
    p::Ticket accepted,retired;
    p::Submit result=p::Submit::accepted;
    std::function<void(p::Fresh&)> onObserve;
    std::function<void()> onSubmit;
    p::Fresh observe(const p::Ticket& ticket) noexcept override {
        ++observed;
        const auto& r=*ticket->reviewed;
        p::Fresh reply{ticket,r.app,p::consent::Access::allowed,p::PermissionProof::freshAwaitedSameApp,
                       r.input,r.format.format,r.folder,true,true};
        if(onObserve) onObserve(reply);
        return reply;
    }
    p::Submit submit(const p::Ticket& ticket) noexcept override {
        ++submitted;accepted=ticket;
        if(onSubmit) onSubmit();
        return result;
    }
    void revoke(const p::Ticket& ticket) noexcept override {++revoked;retired=ticket;}
};

void disabled() {
    Provider b;
    p::Presenter state(b);
    need(!state.offer(review()) && state.state()==p::State::off && !state.mayStart(),"default OFF");
    need(!state.start(std::make_shared<const p::Review>(review()),true) &&
         !state.settle({{},p::Outcome::verifiedExactPair,true,24}),"disabled consumes no actions");
    state.retire();
    need(!b.observed&&!b.submitted&&!b.revoked,"no backends touched when off");
}

void freshBlocks() {
    for (unsigned failure=0;failure<12;++failure) {
        Provider provider;
        p::Presenter host(provider,true);
        provider.onObserve=[&](p::Fresh& f) {
            switch(failure) {
                case 0: f.access=p::consent::Access::denied;break;
                case 1: f.permission=p::PermissionProof::diagnosticOnly;break;
                case 2: ++f.app.user;break;
                case 3: ++f.app.application;break;
                case 4: ++f.app.window;break;
                case 5: ++f.app.policy;break;
                case 6: ++f.input.incarnation;break;
                case 7: f.input.monoChannel=0;break;
                case 8: f.exactEndpoint=false;break;
                case 9: ++f.folder.file[0];break;
                case 10: f.exactPinnedFolder=false;break;
                case 11: f.ticket=std::make_shared<const p::Command>(*f.ticket);break;
            }
        };
        const auto shown=host.offer(review());
        need(bool(shown) && host.mayStart(),"valid reviewed snapshot arms only the visible gesture");
        need(!host.start(shown,true) && provider.observed==1 && provider.submitted==0 &&
             host.state()==p::State::noPublication && !host.mayStart(),"deny/stale independent facts never submit");
        const auto expected=failure<=5 || failure==11?p::Block::permission:failure<=8?p::Block::input:p::Block::folder;
        need(host.block()==expected && host.copy().find("本次未保存")!=std::string_view::npos,
             "blocked guidance says verified no publication with exact reason");
        need(!host.start(shown,true) && !host.offer(review()) && provider.observed==1,"no fallback or repeat of reviewed click");
    }
}

void outcomes() {
    Provider provider;
    p::Presenter host(provider,true);
    auto invalid=review();
    invalid.folder.leaf=L"..\\wrong";
    need(!host.offer(invalid),"cannot offer a path");
    invalid=review();
    invalid.app.incarnation++;
    need(!host.offer(invalid),"app receipt and endpoint scope must agree");
    const auto oldReview=host.offer(review());
    auto selected=review(10);
    const auto shown=host.offer(selected);
    selected.folder.leaf=L"unrelated";
    need(!host.start(oldReview,true) && !host.start(shown,false) &&
         !host.start(std::make_shared<const p::Review>(*shown),true) && !provider.observed,
         "no stale displayed control, synthetic clicks or copied offers");
    need(host.start(shown,true) && host.state()==p::State::running &&
         provider.observed==1 && provider.submitted==1 && provider.accepted->reviewed->folder.leaf==L"explicit-take",
         "one click, one fresh preflight, one exact work order");
    const auto ticket=provider.accepted;
    need(!host.start(shown,true) && !host.offer(review(11)) &&
         !host.settle({std::make_shared<const p::Command>(*ticket),p::Outcome::verifiedExactPair,true,20}),
         "busy cannot submit or accept copied outcome");
    need(host.settle({ticket,p::Outcome::verifiedExactPair,true,512}) &&
         host.state()==p::State::published && host.copy().find("raw.wav")!=std::string_view::npos &&
         host.copy().find("wet.wav")!=std::string_view::npos,"success reports both verified files");
    need(!host.settle({ticket,p::Outcome::confirmedNoRename,true}) && !host.offer(review(10)),
         "late completion cannot rewrite the terminal saved receipt");
    const auto second=host.offer(review(11));
    need(host.start(second,true),"fresh explicit later scope may start");
    need(host.settle({provider.accepted,p::Outcome::confirmedNoRename,true}) &&
         host.state()==p::State::noPublication && host.copy().find("没有保存")!=std::string_view::npos,
         "positive no-rename receipt is distinct from unconfirmed");
}
void ambiguityAndRetire() {
    {
        Provider provider;
        p::Presenter host(provider,true);
        provider.result=p::Submit::refusedBeforeAdmission;
        const auto selected=host.offer(review());
        need(!host.start(selected,true) && host.state()==p::State::noPublication &&
             host.block()==p::Block::notSubmitted && provider.observed==1 && provider.submitted==1,
             "affirmatively refused submission verifies no publication and never retries");
        need(!host.start(selected,true) && !host.settle({provider.accepted,p::Outcome::verifiedExactPair,true,15}),
             "no late positive update can adopt a definitely unsubmitted command");
    }
    for(bool uncertainSubmit:{false,true}) {
        Provider provider;
        p::Presenter host(provider,true);
        if(uncertainSubmit) provider.result=p::Submit::uncertain;
        const auto chosen=host.offer(review());
        need(host.start(chosen,true)!=uncertainSubmit && provider.submitted==1,"no retries after uncertain admission");
        const auto exact=provider.accepted;
        if(!uncertainSubmit) {
            host.retire();host.retire();
            need(provider.revoked==1 && provider.retired==exact && host.state()==p::State::retiring,
                 "late revoke reaches exact, never retires another session");
            need(host.settle({exact,p::Outcome::renameAdmittedUnknown,true}),"post-rename uncertainty settles only as unknown");
        }
        need(host.state()==p::State::unknown && !host.offer(review(10)) && !host.mayStart() &&
             host.copy().find("只读核对")!=std::string_view::npos && host.copy().find("不要重复保存")!=std::string_view::npos,
             "unknown stays blocked and directs read-only review, never blind retry");
        need(host.settle({exact,p::Outcome::verifiedExactPair,false,512}) && host.state()==p::State::unknown,
             "unsettled owner cannot confirm publication");
        need(host.settle({exact,p::Outcome::verifiedExactPair,true,0}) && host.state()==p::State::unknown,
             "unreadable or empty result is still unknown");
        need(host.settle({exact,p::Outcome::verifiedExactPair,true,512}) &&
             host.state()==p::State::published && provider.submitted==1,
             "fresh positive receipt of exact already-admitted pair is preserved despite revoke, no second write");
    }
    {
        Provider provider;
        p::Presenter host(provider,true);
        provider.onObserve=[&](p::Fresh&){host.retire();host.retire();};
        const auto selected=host.offer(review());
        need(!host.start(selected,true) && !provider.submitted && !provider.revoked &&
             host.state()==p::State::noPublication,"reentrant revocation during proof never admits a writer");
    }
    {
        Provider provider;
        p::Presenter host(provider,true);
        provider.onSubmit=[&]{
            host.retire();
            need(!host.settle({provider.accepted,p::Outcome::verifiedExactPair,true,512}),
                 "completion must go through the owner after submit returns");
        };
        auto selected=host.offer(review());
        need(!host.start(selected,true) && host.state()==p::State::retiring &&
             provider.retired==provider.accepted,"reentrant revoke is retained across admission return");
        need(host.settle({provider.accepted,p::Outcome::stoppedBeforeRename,true}) &&
             host.state()==p::State::noPublication,"admitted command known discarded before rename");
    }
}
void monotonicRenameEvidence() {
    struct Earlier {p::Outcome outcome;bool terminal;};
    for(auto admitted:{Earlier{p::Outcome::renameAdmittedUnknown,true},
                       Earlier{p::Outcome::renameAdmittedUnknown,false},
                       Earlier{p::Outcome::verifiedExactPair,true}}) {
        Provider provider;
        p::Presenter host(provider,true);
        const auto shown=host.offer(review());
        need(host.start(shown,true),"exact review begins a new isolated command");
        const auto ticket=provider.accepted;
        // Even a nonterminal admission or a malformed positive report with
        // zero verified frames may not be followed by a verified negative.
        need(host.settle({ticket,admitted.outcome,admitted.terminal,0}) &&
             host.state()==p::State::unknown,"admitted but unverified stays unknown");
        for(auto contradiction:{p::Outcome::stoppedBeforeRename,p::Outcome::confirmedNoRename}) {
            need(!host.settle({ticket,contradiction,true,0}) && host.state()==p::State::unknown &&
                 !host.mayStart() && !host.offer(review(10)) && !host.start(shown,true) &&
                 host.copy().find("不要重复保存")!=std::string_view::npos,
                 "contradictory negative cannot release exact attempted rename or enable another gesture");
        }
        host.retire();
        need(provider.revoked==1 && provider.retired==ticket &&
             !host.settle({std::make_shared<const p::Command>(*ticket),p::Outcome::verifiedExactPair,true,512}),
             "retire exact ticket only; reconstructed positive report cannot release it");
        need(host.settle({ticket,p::Outcome::verifiedExactPair,true,512}) &&
             host.state()==p::State::published && provider.submitted==1,
             "only positive verified readback releases admitted unknown");
        const auto later=host.offer(review(10));
        need(host.start(later,true) && provider.accepted!=ticket &&
             !host.settle({ticket,p::Outcome::renameAdmittedUnknown,true,0}) &&
             host.settle({provider.accepted,p::Outcome::confirmedNoRename,true,0}),
             "latch does not transfer to a correctly renewed job or a stale callback");
    }
    {
        Provider provider;
        p::Presenter host(provider,true);
        provider.result=p::Submit::uncertain;
        const auto shown=host.offer(review());
        need(!host.start(shown,true) && host.state()==p::State::unknown,"lost delivery acknowledgment is generic unknown");
        const auto ticket=provider.accepted;
        need(host.settle({ticket}) &&
             !host.settle({std::make_shared<const p::Command>(*ticket),p::Outcome::renameAdmittedUnknown,true,0}),
             "default unknown and forged admission do not assert that the exact rename crossed");
        need(host.settle({ticket,p::Outcome::stoppedBeforeRename,true,0}) &&
             host.state()==p::State::noPublication && provider.submitted==1,
             "generic delivery unknown may resolve only with exact affirmative no-rename evidence");
    }
}
}
int main() {
    disabled();freshBlocks();outcomes();ambiguityAndRetire();monotonicRenameEvidence();
    std::cout<<"PASS Windows Workbench paired-recording presenter "<<checks<<" assertions, synthetic ports only\n";
}
