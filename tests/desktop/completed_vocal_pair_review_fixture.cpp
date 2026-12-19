#include "apps/desktop/completed_vocal_pair_review.hpp"
#include <cstdlib>
#include <iostream>

namespace pair=voxgleam::desktop::completed_vocal;
namespace rev=pair::review;
namespace {
unsigned count{};
void check(bool value,const char* text) {
    if (!value) {std::cerr<<"FAIL "<<text<<'\n';std::exit(1);} ++count;
}
}
int main() {
    using enum rev::Action;
    constexpr rev::Id owner=7;
    const pair::Ticket t{owner,8,9,10};
    const rev::Endpoint e{7,21,48000,2};
    rev::Controller c(owner);
    rev::Facts f;
    auto read=[&]{return c.present(f);};
    auto tap=[&](rev::Action a,std::uint64_t target=0){
        const auto down=c.press(a,f,target); return down?c.release(*down,f,true):std::optional<rev::Intent>{};
    };
    check(read().source==rev::SourceNote::notVisible && !tap(play),"no default mounting or playback");
    f.visible=true;
    check(read().source==rev::SourceNote::noTake && !tap(load) && !tap(play),"nothing saved");
    f.evidence=rev::Source::pending;
    check(read().source==rev::SourceNote::saving && !tap(play),"pending is not a take");
    f.take=t; f.rate=48000; f.frames=48000*181; f.evidence=rev::Source::unavailable;
    check(read().source==rev::SourceNote::overLimit && !tap(load),"actual >180s receipt retains files but blocks readback");
    f.frames=0;
    check(read().source==rev::SourceNote::unavailable && !tap(load),"missing evidence is not an overlong claim");
    f.frames=48000*180; f.evidence=rev::Source::offered;
    check(read().source==rev::SourceNote::loadOffered && read().load && !tap(chooseOutput),"exactly 180s offered; load first");
    auto loadDown=c.press(load,f); check(bool(loadDown),"explicit load has offered gesture");
    check(!c.release(*loadDown,f,false),"synthetic/unconfirmed release cannot load");
    auto l=c.release(*loadDown,f,true);
    check(l && l->action==load && l->take==t && !l->output.valid() && !l->playbackLease,"load intent is only readback, no output scope");
    check(!c.release(*loadDown,f,true) && !read().play,"release gesture single-use and never autoplays");
    f.evidence=rev::Source::loading;
    check(read().source==rev::SourceNote::loading && !tap(load) && !tap(play),"actual worker pending");
    f.evidence=rev::Source::verified; f.frame=70;
    check(read().source==rev::SourceNote::verified && read().output==rev::OutputNote::notAttached &&
          !tap(chooseOutput) && !tap(play) && !tap(pause),"no output adapter never looks playable");
    check(read().frame==70 && read().frames==f.frames && read().lane==pair::Lane::rawInput,"one labelled timeline");
    const auto w=tap(wet);
    check(w && w->lane==pair::Lane::printedVocal && !w->frame && !w->playbackLease &&
          read().lane==pair::Lane::rawInput && !read().play,"wet choice only; UI waits for actual selection reply");
    f.lane=pair::Lane::printedVocal;
    check(read().frame==70 && read().lane==pair::Lane::printedVocal,"lane selection does not reset playhead");
    check(!tap(seek,f.frames+1),"seek cannot exceed sealed frames");
    auto seekCmd=tap(seek,4002);
    check(seekCmd && seekCmd->frame==4002 && read().frame==70,"exact seek is not optimistic playback movement");
    f.frame=4002;
    f.route=rev::Route::unselected;
    check(read().output==rev::OutputNote::occupied && !tap(chooseOutput),"cannot acquire against a busy workspace");
    f.mayAcquireOutput=true;
    check(read().output==rev::OutputNote::chooseOutput && !tap(play),"no default selection");
    const auto ch=tap(chooseOutput);
    check(ch && ch->action==chooseOutput && !ch->output.valid() && !read().play,"chooser intent cannot open an endpoint");
    f.route=rev::Route::offered;
    check(read().output==rev::OutputNote::invalidSelection && !tap(play),"offered but no exact output identity");
    f.explicitOutput=e; f.explicitOutput.channels=1;
    check(read().output==rev::OutputNote::stereoRequired && !tap(play),"never downmix to fit mono");
    f.explicitOutput=e; f.explicitOutput.rate=44100;
    check(read().output==rev::OutputNote::rateMismatch && !tap(play),"no silent sample-rate conversion");
    f.explicitOutput=e; f.route=rev::Route::stale;
    check(read().output==rev::OutputNote::invalidSelection && !tap(play),"stale selected endpoint not playable");
    f.route=rev::Route::offered;
    auto early=c.press(play,f); check(bool(early),"explicit Play on preflight");
    ++f.explicitOutput.catalog;
    check(!c.release(*early,f,true),"pressed Play may not inherit new output catalog");
    f.explicitOutput=e; auto oldTake=c.press(play,f); check(bool(oldTake),"Play for exact old take");
    ++f.take.savedVersion;
    check(!c.release(*oldTake,f,true),"pressed Play may not inherit another saved take");
    f.take=t; auto playDown=c.press(play,f); check(bool(playDown),"Play with exact output and take");
    ++f.frame;
    auto p=c.release(*playDown,f,true);
    check(p && p->output==e && p->take==t && p->frame==f.frame && p->lane==pair::Lane::printedVocal,
          "cursor tick alone harmless; command retains output and take identities");
    check(read().output==rev::OutputNote::playOffered && !read().stop,"request is not a positive native start receipt");
    f.playback={rev::Motion::opening,t,e,41,false,false};
    check(read().output==rev::OutputNote::opening && !tap(play) && !tap(pause) && !tap(chooseOutput),"blocked while opening");
    f.playback.state=rev::Motion::playing;
    check(read().output==rev::OutputNote::playing && !tap(pause) && !tap(chooseOutput),"native Stop-only does not pretend to support Pause");
    check(!tap(seek,12),"readback owner must not pretend to support live seek");
    f.playback.liveSeekSupported=true;
    const auto jump=tap(seek,404);
    check(jump && jump->frame==404 && jump->playbackLease==41,"capable owner receives exact seek on current lease");
    auto liveSwitch=tap(raw);
    check(liveSwitch && liveSwitch->take==t && liveSwitch->output==e && liveSwitch->playbackLease==41 && !liveSwitch->frame,
          "live switch scoped to same take, endpoint, native lease and position");
    auto oldStop=c.press(stop,f); check(bool(oldStop),"positive live lease can be stopped");
    ++f.playback.lease;
    check(!c.release(*oldStop,f,true),"stale Stop never closes later output");
    f.playback.pauseSupported=true;
    const auto pauseIntent=tap(pause);
    check(pauseIntent && pauseIntent->playbackLease==42 && read().output==rev::OutputNote::playing,"true Pause sends exact lease; only actual ack changes label");
    f.playback.state=rev::Motion::paused;
    check(read().output==rev::OutputNote::paused && read().play && read().frame==f.frame,"paused retain shared position for explicit resume");
    const auto resume=tap(play);
    check(resume && resume->playbackLease==42 && !resume->frame,"resume is explicit and keeps cursor");
    f.evidence=rev::Source::stale; ++f.take.savedVersion;
    check(read().source==rev::SourceNote::stale && read().output==rev::OutputNote::releaseRequired &&
          !tap(play) && !tap(chooseOutput),"stale source can neither play nor occupy another output");
    const auto end=tap(stop);
    check(end && end->take==t && end->output==e && end->playbackLease==42,"explicit Stop targets its old held lease only");
    f.playback.state=rev::Motion::stopping;
    check(read().output==rev::OutputNote::stopping && !tap(stop),"Stop request waits for owner drain");
    f.playback.state=rev::Motion::quarantined;
    check(read().output==rev::OutputNote::quarantined && !tap(play) && !tap(chooseOutput),"unknown native drain does not re-enable playback");
    const auto retry=tap(stop);
    check(retry && retry->playbackLease==42 && retry->take==t,"uncertain native drain permits explicit Stop retry only");
    f.playback.state=rev::Motion::idle;
    check(read().output==rev::OutputNote::releaseRequired && !tap(load),"idle label may not hide retained lease");
    f.playback={}; f.evidence=rev::Source::verified; f.take=t;
    f.frame=751; // Positive drain; the owner explicitly supplied its last rendered cursor.
    check(read().output==rev::OutputNote::playOffered && read().frame==751 && !read().stop,
          "drain releases old output but never resumes without a fresh click");
    const auto replay=tap(play);
    check(replay && replay->frame==751 && !replay->playbackLease && replay->output==e,
          "after drain, new explicit Play uses owner-reported last frame and no retired lease");
    f.frame=f.frames;
    const auto fromEnd=tap(play);
    check(fromEnd && fromEnd->frame==0 && read().frame==f.frames,"EOF restart only on explicit fresh Play");
    f.visible=false;
    check(read().source==rev::SourceNote::notVisible && !tap(play) && !tap(stop) && !tap(seek,0),"hidden review inert");
    f.visible=true; f.take.owner++;
    check(read().source==rev::SourceNote::stale && !tap(play),"other mount's take cannot be operated");
    check(*rev::label(rev::SourceNote::overLimit) && *rev::label(rev::OutputNote::notAttached),"disable states have user-visible copy");
    std::cout<<count<<" paired review control checks passed\n";
}
