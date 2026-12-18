// No WinRT request, microphone, watcher, or COM activation is run. The
// real NativePort reviewer is linked and must reject every generic fake.
#include "core/recording/windows_mic_consent_candidate.hpp"
#include <cstdio>
#include <stdexcept>

namespace voxgleam::recording::windows_mic_consent {
struct LocalReviewFixture {
    template<class Check> static LocalReviewResult consume(Ledger& ledger,const LocalReviewGesture& click,
                                                           Context scope,Check&& check) noexcept {
        return ledger.consumeLocalReview(click,scope,check);
    }
};
}
namespace c=voxgleam::recording::windows_mic_consent;
namespace {
c::Time now{};
c::Time clockRead() noexcept {return now;}
constexpr c::Context exact{7,8,9,10,11,12,13};
void need(bool ok,const char* why) {if(!ok) throw std::runtime_error(why);}
struct State {
    c::Ledger* reenter{};
    c::Access initial{c::Access::allowed},live{c::Access::allowed};
    unsigned launches{},polls{},reads{};
    bool foreground{true},monitor{true},loseForegroundDuringRead{},cancelOnlyLocalReview{};
    c::Port* instance{};
};
class Fake final : public c::Port {
public:
    explicit Fake(State& s):state(s) {state.instance=this;}
    c::Launch start(const c::StartWindow& click) noexcept override {
        if(!click.claim()) return c::Launch::notStarted;
        ++state.launches;
        return c::Launch::pending;
    }
    std::optional<c::Terminal> poll() noexcept override {++state.polls;return c::Terminal{state.initial};}
    bool monitorCurrent() const noexcept override {return state.monitor;}
    c::Access check() noexcept override {
        ++state.reads;
        if (state.loseForegroundDuringRead) state.foreground=false;
        if (state.reenter) {
            if(state.cancelOnlyLocalReview) state.reenter->cancelLocalReview();
            else state.reenter->leave();
        }
        return state.live;
    }
private:
    State& state;
};
struct Example {
    State state;
    c::Ledger ledger{clockRead};
    void begin() {
        now=c::Time{};
        ledger.enter(exact);
        need(!ledger.explicitLocalReviewPress(exact,true),"armed second gesture without positive terminal");
        const auto one=ledger.explicitPress(exact,true);
        need(one && ledger.submit(*one,exact,std::make_unique<Fake>(state)) &&
             !ledger.explicitLocalReviewPress(exact,true),"first request was missing or pending counted as approval");
    }
    c::LocalReviewResult test(const c::LocalReviewGesture& click,c::Context chosen=exact) {
        return c::LocalReviewFixture::consume(ledger,click,chosen,[&](const c::Port& exactPort,c::Context view) noexcept {
            return &exactPort==state.instance && view==exact && state.foreground;
        });
    }
};
}
int main() try {
    {
        Example x;x.begin();x.ledger.tick();
        need(!x.ledger.explicitLocalReviewPress(exact,false),"implicit review armed");
        auto attempt=x.ledger.explicitLocalReviewPress(exact,true);
        need(attempt && c::completeNativeLocalReview(x.ledger,*attempt,exact)==c::LocalReviewResult::unavailable &&
             x.state.reads==0 && x.state.launches==1,"generic port was admitted to native local review");
        need(x.test(*attempt)==c::LocalReviewResult::stale,"native refusal left reusable second gesture");

        const auto staleClick=x.ledger.explicitLocalReviewPress(exact,true);
        const auto currentClick=x.ledger.explicitLocalReviewPress(exact,true);
        need(staleClick && currentClick && x.test(*staleClick)==c::LocalReviewResult::stale &&
             !x.state.reads,"superseded second click reached recheck");
        auto wrong=exact; ++wrong.incarnation;
        need(x.test(*currentClick,wrong)==c::LocalReviewResult::stale && !x.state.reads &&
             x.test(*currentClick)==c::LocalReviewResult::stale,"different row accepted or click replayed");
        const auto click=x.ledger.explicitLocalReviewPress(exact,true);
        need(click && x.test(*click)==c::LocalReviewResult::appAllowedNow &&
             x.test(*click)==c::LocalReviewResult::stale && x.state.reads==1 &&
             x.state.launches==1 && x.state.polls==1,"same-object fresh check did not consume one distinct click");
    }
    {
        Example x;x.begin();x.ledger.tick();
        auto click=x.ledger.explicitLocalReviewPress(exact,true);
        x.state.foreground=false;
        need(click && x.test(*click)==c::LocalReviewResult::unavailable && x.state.reads==0,
             "foreground loss before check still read permission");
        x.state.foreground=true; x.state.loseForegroundDuringRead=true;
        click=x.ledger.explicitLocalReviewPress(exact,true);
        need(click && x.test(*click)==c::LocalReviewResult::unavailable &&
             x.state.reads==1 && x.state.launches==1 && !x.ledger.explicitLocalReviewPress(exact,true),
             "foreground loss during check published an old observation");
    }
    {
        Example x;x.begin();x.ledger.tick();
        auto click=x.ledger.explicitLocalReviewPress(exact,true);
        x.ledger.cancelLocalReview();
        need(click && x.test(*click)==c::LocalReviewResult::stale && x.state.reads==0,
             "cancelled second gesture still reached the recheck");
        click=x.ledger.explicitLocalReviewPress(exact,true);
        x.ledger.cancel();
        need(click && x.test(*click)==c::LocalReviewResult::stale && x.state.reads==0,
             "explicit approval cancellation leaked a local review");
    }
    {
        Example x;x.begin();x.ledger.tick();
        auto click=x.ledger.explicitLocalReviewPress(exact,true);
        x.state.reenter=&x.ledger;
        need(click && x.test(*click)==c::LocalReviewResult::unavailable &&
             !x.ledger.explicitLocalReviewPress(exact,true) && x.state.reads==1 && x.state.launches==1,
             "reentrant leave let a late read publish");
    }
    {
        Example x;x.begin();x.ledger.tick();
        const auto click=x.ledger.explicitLocalReviewPress(exact,true);
        x.state.reenter=&x.ledger; x.state.cancelOnlyLocalReview=true;
        need(click && x.test(*click)==c::LocalReviewResult::stale &&
             x.ledger.explicitLocalReviewPress(exact,true) && x.state.reads==1 && x.state.launches==1,
             "reentrant cancellation did not discard the current second check or retired the first approval");
    }
    {
        Example x;x.state.initial=c::Access::denied;x.begin();x.ledger.tick();
        need(!x.ledger.explicitLocalReviewPress(exact,true) && x.state.reads==0 &&
             x.state.launches==1,"terminal denial became eligible");
    }
    {
        Example x;x.begin();x.ledger.cancel();x.ledger.tick();
        need(!x.ledger.explicitLocalReviewPress(exact,true) && x.state.reads==0 &&
             x.state.launches==1,"late allowed terminal after cancel became eligible");
    }
    {
        Example x;x.begin();x.ledger.tick();
        const auto click=x.ledger.explicitLocalReviewPress(exact,true);
        now+=std::chrono::milliseconds(750);
        need(click && x.test(*click)==c::LocalReviewResult::stale && !x.state.reads,
             "expired second click entered native check");
        now+=std::chrono::seconds(30);
        need(!x.ledger.explicitLocalReviewPress(exact,true),"second click extended the first approval lifetime");
    }
    std::puts("PASS separate local app review: terminal/foreground/context/one-use/cancel rechecks, fake denied at native boundary, no additional requests or native audio");
    return 0;
} catch(const std::exception& e) {
    std::fprintf(stderr,"FAIL %s\n",e.what());
    return 1;
}
