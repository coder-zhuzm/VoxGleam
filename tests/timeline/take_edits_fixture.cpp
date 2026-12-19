#include "core/timeline/take_edits.hpp"
#include <cstdlib>
#include <iostream>

namespace x=voxgleam::timeline;
using enum x::Status;
namespace {
unsigned checks{};
void check(bool value,const char* name) {
    if(!value) {std::cerr<<"FAIL "<<name<<'\n';std::exit(1);} ++checks;
}
}
int main() {
    constexpr x::Frame origin=(x::Frame{1}<<40)+57;
    constexpr x::SourceStamp take{11,301,48000,origin,9}, another{20,303,48000,0,5};
    const std::array catalog{take,another};
    const std::array initial{x::Clip{44,take,{0,9},2},x::Clip{5,another,{0,2},16}};
    auto editor=x::Editor::create(48000,initial,catalog);
    check(editor && editor->rate()==48000 && editor->undoDepth()==0,"initial two sources, nonzero placement and gap");
    check(editor->locate(2,catalog)->absoluteFrame==origin && editor->locate(10,catalog)->relativeFrame==8 &&
          !editor->locate(11,catalog) && !editor->locate(1,catalog),"half-open interval with >32-bit source origin");
    const auto initialRevision=editor->revision();
    check(editor->split(initialRevision,44,2,catalog)==invalidRange &&
          editor->split(initialRevision,44,11,catalog)==invalidRange &&
          editor->split(initialRevision,404,6,catalog)==unknownClip,"split endpoints and unknown ID rejected");
    check(editor->trim(initialRevision,44,{3,3},catalog)==invalidRange &&
          editor->trim(initialRevision,44,{5,4},catalog)==invalidRange &&
          editor->trim(initialRevision,44,{1,10},catalog)==invalidRange &&
          editor->trim(initialRevision,44,{2,12},catalog)==invalidRange,"trim forbids empty, reversed, and extending bounds");
    check(editor->trim(initialRevision,44,{2,11},catalog)==unchanged && !editor->undoDepth() &&
          editor->revision()==initialRevision,"no-op and rejects neither mutate nor add history");
    check(editor->split(initialRevision,44,6,catalog)==ok && editor->clips().size()==3,"split actual inside boundary");
    const auto rightId=editor->clips()[1].id;
    check(rightId==45 && editor->locate(6,catalog)->clip==rightId && editor->locate(5,catalog)->clip==44 &&
          editor->locate(6,catalog)->relativeFrame==4,"right side owns boundary and a stable fresh ID");
    const auto splitRevision=editor->revision();
    check(editor->trim(initialRevision,44,{3,5},catalog)==staleRevision && editor->undo(initialRevision,catalog)==staleRevision,
          "stale gesture can't apply to new edit or undo it");
    check(editor->trim(splitRevision,44,{3,5},catalog)==ok &&
          editor->trim(editor->revision(),rightId,{7,9},catalog)==ok,"trim both independent sides");
    check(editor->clips()[2]==initial[1],"other take stays at exact original placement");
    const auto l=editor->resolve(44,catalog),r=editor->resolve(rightId,catalog);
    check(l && l->sourceRange==x::Range{1,3} && l->timelineRange==x::Range{3,5} &&
          r && r->sourceRange==x::Range{5,7} && r->timelineRange==x::Range{7,9},"resolved spans are non-ripple");
    for(const auto gap:{0u,1u,2u,5u,6u,9u,10u,15u,18u}) check(!editor->locate(gap,catalog),"gaps stay empty");
    const std::array<std::pair<x::Frame,x::Frame>,4> map{{{3,1},{4,2},{7,5},{8,6}}};
    // Independent example channels: common frame indexes, no downmix or
    // reassignment of either processed channel. Only metadata is edited.
    constexpr std::array raw{5,3,7,0,1,8,2,-4,6};
    constexpr std::array wetL{6,1,4,9,2,-8,3,5,-1},wetR{-10,4,-12,-9,8,90,-42,1,22};
    for(const auto& [t,f]:map) {
        const auto sample=editor->locate(t,catalog);
        check(sample && sample->source==take && sample->relativeFrame==f && sample->absoluteFrame==origin+f,
              "both linked stems have the exact same relative and absolute mapped frame");
        const auto i=sample->relativeFrame;
        check(raw[i]==raw[f] && wetL[i]==wetL[f] && wetR[i]==wetR[f] && wetL[i]!=wetR[i],"independent wet channels kept");
    }
    const auto savedRevision=editor->revision();
    auto changed=catalog; ++changed[0].revision;
    check(!editor->locate(3,changed) && !editor->resolve(rightId,changed) &&
          editor->undo(savedRevision,changed)==sourceUnavailable &&
          editor->trim(savedRevision,44,{3,4},changed)==sourceUnavailable &&
          editor->revision()==savedRevision && editor->undoDepth()==3,"replacement cannot resume, edit or lose history");
    changed=catalog; ++changed[0].firstFrame;
    check(!editor->locate(3,changed),"changed origin rejected even with original revision");
    changed=catalog; --changed[0].frames;
    check(!editor->resolve(44,changed),"changed source span rejected");
    check(!editor->resolve(44,std::span(catalog).last(1)) &&
          editor->split(savedRevision,44,4,std::span(catalog).last(1))==sourceUnavailable &&
          !editor->locate(16,std::span(catalog).first(1)),"missing sources rejected without guesses or substitute lane");
    check(editor->locate(16,std::span(catalog).last(1))->source==another,"read-only resolve is local to its exact span");
    for(unsigned i=0;i<3;++i) check(editor->undo(editor->revision(),catalog)==ok,"undo previous metadata revision");
    check(std::ranges::equal(editor->clips(),initial) && editor->undoDepth()==0 &&
          editor->revision()!=initialRevision && !editor->resolve(rightId,catalog),"exact round-trip without reuse of session revision");
    check(editor->undo(editor->revision(),catalog)==nothingToUndo && editor->split(editor->revision(),44,6,catalog)==ok &&
          editor->clips()[1].id!=rightId,"undo removes right clip ID permanently");

    auto invalid=initial;invalid[1].timelineBegin=10;
    check(x::validate(48000,invalid,catalog)==overlap,"overlapping clips rejected");
    invalid[1].timelineBegin=11;
    check(x::validate(48000,invalid,catalog)==ok,"adjacent but not overlapping allowed");
    invalid=initial;invalid[1].id=44;
    check(x::validate(48000,invalid,catalog)==invalidLayout,"duplicate clip IDs rejected");
    invalid=initial;std::swap(invalid[0],invalid[1]);
    check(x::validate(48000,invalid,catalog)!=ok,"noncanonical order rejected instead of silently reordered");
    invalid=initial;invalid[0].sourceRange={8,10};
    check(x::validate(48000,invalid,catalog)==invalidRange,"source end must be within verified full take");
    invalid=initial;invalid[0].timelineBegin=x::maxFrame-8;
    check(x::validate(48000,invalid,catalog)==invalidRange,"timeline one-past overflow rejected");
    const std::array final{x::Clip{7,take,{0,9},x::maxFrame-9}};
    auto edge=x::Editor::create(48000,final,catalog);
    check(edge && edge->locate(x::maxFrame-1,catalog)->relativeFrame==8 &&
          !edge->locate(x::maxFrame,catalog) && edge->split(edge->revision(),7,x::maxFrame-1,catalog)==ok,
          "highest representable exclusive end, precise split and location");
    const std::array badAbsolute{x::SourceStamp{11,9,48000,x::maxFrame-8,9}};
    check(x::validate(48000,{},badAbsolute)==invalidCatalog,"device time overflow rejected before edit");
    const std::array malformed{take,take}, inverted{another,take};
    check(x::validate(48000,initial,malformed)==invalidCatalog && x::validate(48000,initial,inverted)==invalidCatalog,
          "ambiguous or unordered take catalog fails closed");
    check(x::validate(44100,initial,catalog)==rateMismatch && !x::Editor::create(96000,initial,catalog),"no rate guessing or resampling");
    const std::array exhausted{x::Clip{x::maxFrame,take,{0,9},0}};
    auto ids=x::Editor::create(48000,exhausted,catalog);
    check(ids && ids->split(ids->revision(),x::maxFrame,1,catalog)==limit && ids->undoDepth()==0,"clip ID cannot wrap into a prior ID");
    auto empty=x::Editor::create(48000,{},{});
    check(empty && !empty->locate(0,{}) && !empty->resolve(1,{}) && empty->undo(empty->revision(),{})==nothingToUndo,"empty editor safe");

    const x::SourceStamp longTake{100,500,44100,0,300};
    const std::array longCatalog{longTake};
    const std::array whole{x::Clip{1,longTake,{0,300},0}};
    auto history=x::Editor::create(44100,whole,longCatalog);
    check(bool(history),"bounded history source");
    for(x::Frame i=1;i<=40;++i) check(history->trim(history->revision(),1,{i,300},longCatalog)==ok,"repeated bounded trims");
    check(history->undoDepth()==x::maxUndo,"bounded history retains recent edits only");
    for(unsigned i=0;i<x::maxUndo;++i) check(history->undo(history->revision(),longCatalog)==ok,"retained history available");
    check(history->clips()[0].timelineBegin==8 && history->undo(history->revision(),longCatalog)==nothingToUndo,
          "history floor explicit, no fabricated original");
    std::cout<<checks<<" non-destructive take timeline checks passed\n";
}
