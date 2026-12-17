// Tests the same adapter included by opt-in Output. No device, no JUCE,
// no audio endpoint API. The private seam is callback-completion only.
#define VOXGLEAM_ANALYSIS_QUIESCENCE_TEST 1
#include "apps/desktop/analysis_output_quiescence.hpp"
#include "apps/desktop/analysis_exit_protection.hpp"
#include <algorithm>
#include <array>
#include <barrier>
#include <thread>
#include <cstdio>
#include <cstdlib>
#include <string_view>

namespace desktop::analysisOutput {
struct QuiescenceFixture {
    static auto observeCallback(OwnedPreview& owner) { return owner.state_.load(); }
    static auto publishedCallback(OwnedPreview& owner) { return owner.acknowledged_.load(); }
    template<class BeforeStore> static void completeCallback(OwnedPreview& owner,std::uint64_t state,
                                                              float* const* out,BeforeStore barrier) {
        owner.completePausedBlock(state,out,2,4,barrier);
    }
    static void completeCallback(OwnedPreview& owner,std::uint64_t state,float* const* out) {
        completeCallback(owner,state,out,[]() noexcept {});
    }
};
}
using namespace desktop::analysisOutput;

void check(bool condition,std::string_view cause) {
    if (!condition) {
        std::fprintf(stderr,"FAIL %.*s\n",static_cast<int>(cause.size()),cause.data());
        std::exit(1);
    }
}
struct Rig {
    OwnedPreview observer;
    OwnedPreview::Controls player=observer.controls();
    std::array<float,256> waveform;
    std::array<float,8> left{},right{};
    std::array<float*,2> output{left.data(),right.data()};
    int endpoint{},other{};

    void bind(unsigned n=2) {
        observer.retire();
        waveform.fill(.375f);
        const voxgleam::playback::Clip clip{waveform.data(),waveform.size()};
        check(observer.prepare(&clip,1,48000),"bounded in-memory audio prepared");
        observer.begin(&endpoint,n);
    }
    void start(unsigned n=2) {
        bind(n);
        observer.aboutToStart(&endpoint,true,n);
        observer.didStart(&endpoint);
    }
    void pause() {
        player.setPlaying(true);
        observer.render(output.data(),2,4);
        check(player.isPlaying() && left[0]==.375f && right[0]==.375f,"actual player emits audio before explicit pause");
        player.setPlaying(false);
        check(player.seek(0),"explicit reset is only a seek");
        check(!observer.receipt(),"control request is not the callback ack");
    }
    QuiescenceReceipt acknowledge() {
        observer.render(output.data(),2,4);
        for (const auto* channel:output)
            check(std::all_of(channel,channel+4,[](float v){return v==0.f;}),"every observed channel was zero");
        const auto proof=observer.receipt();
        check(bool(proof) && proof==observer.receipt(),"exact receipt is read-only and repeatable");
        return *proof;
    }
};

void lateCallbackAfterUiChange() {
    Rig r;
    r.start();
    r.pause();
    r.left.fill(0.f);
    r.right.fill(0.f);
    const auto early=QuiescenceFixture::observeCallback(r.observer);
    std::barrier arrived{2}, changed{2};
    std::jthread callback([&] {
        QuiescenceFixture::completeCallback(r.observer,early,r.output.data(),[&]() noexcept {
            arrived.arrive_and_wait();  // Valid old state was already loaded.
            changed.arrive_and_wait();  // Store only after the owner's new command.
        });
    });
    arrived.arrive_and_wait();
    r.player.setPlaying(true);
    r.player.setPlaying(false);
    check(!r.observer.receipt(),"new pause cannot use a pending callback");
    changed.arrive_and_wait();
    callback.join();
    check(QuiescenceFixture::publishedCallback(r.observer)==early,"old value actually stored after the command change");
    check(!r.observer.receipt(),"late atomic store still cannot ack the new command");
    r.acknowledge();
}

void heldOutputProtectsFilesWithoutGrantingRelease() {
    using Block=HeldOutputBlocker;
    constexpr HeldOutputQuit active{true,true,true,true,true,true,true};
    static_assert(protectHeldOutputQuit(active)==Block::fileOperation);
    for (unsigned mask=0;mask<128;++mask) {
        const auto bit=[=](unsigned n) { return (mask&(1U<<n))!=0; };
        const auto got=protectHeldOutputQuit({bit(0),bit(1),bit(2),bit(3),bit(4),bit(5),bit(6)});
        const auto want=(mask&15)!=15 ? Block::none : bit(4) ? Block::fileOperation :
            bit(5) ? Block::openDraft : bit(6) ? Block::dirtyProject : Block::none;
        check(got==want,"all file work and held-Analysis ownership combinations");
    }

    // Exercise the shipping player (no observer) with actual sample blocks.
    // The simulated application ownership is deliberately independent.
    voxgleam::playback::AlignedPlayer player;
    const std::array<float,4> audio{.1f,.2f,.3f,.4f};
    const voxgleam::playback::Clip clip{audio.data(),audio.size()};
    check(player.prepare(&clip,1,48000),"default transport ready");
    std::array<float,4> samples{};
    float* output=samples.data();
    const HeldOutputQuit dirty{true,true,true,true,false,false,true};
    const auto protect=[&](const char* phase) {
        check(protectHeldOutputQuit(dirty)==Block::dirtyProject,phase);
    };
    player.setPlaying(true);
    player.render(&output,1,1);
    check(player.isPlaying() && samples[0]==audio[0],"playing emits audio");
    protect("still protect dirty project while playing");

    player.setPlaying(false);
    protect("pause command is not endpoint release");
    player.render(&output,1,samples.size());
    check(!player.isPlaying() && std::all_of(samples.begin(),samples.end(),[](float f){ return f==0.f; }),
          "confirm synthetic app generated a fully silent block");
    protect("even a full zero app buffer is not endpoint release");

    check(player.seek(0),"simulate explicit rewind");
    player.render(&output,1,samples.size());
    check(!player.isPlaying() && player.position()==0,"rewind applied");
    protect("rewind is not endpoint release");

    player.setPlaying(true);
    player.render(&output,1,samples.size());
    check(!player.isPlaying() && player.position()==audio.size() && samples.back()==audio.back(),
          "EOF is visible during the same nonzero buffer");
    protect("natural end is not endpoint release");

    auto afterIndependentDisconnection=dirty;
    afterIndependentDisconnection.ownsAnalysisOutput=false;
    check(protectHeldOutputQuit(afterIndependentDisconnection)==Block::none,
        "no owned route: leave the independent offline quit guard in charge");
    auto afterExplicitSave=dirty;
    afterExplicitSave.dirtyProject=false;
    check(protectHeldOutputQuit(afterExplicitSave)==Block::none,
        "clean work: no new blocker; keep legacy delegation without promising device drain");
}

int main() {
    heldOutputProtectsFilesWithoutGrantingRelease();
    Rig x;
    check(validCallbackMetadata(x.output.data(),0,2,4),"valid unsigned dimensions before any pointer access");
    check(!validCallbackMetadata(nullptr,0,2,4) &&
          !validCallbackMetadata(x.output.data(),0,2,-1) &&
          !validCallbackMetadata(x.output.data(),0,-1,4) &&
          !validCallbackMetadata(x.output.data(),-1,2,4),
          "invalid metadata rejected without entering the buffer path");
    lateCallbackAfterUiChange();
    check(!x.observer.receipt(),"unread route");
    x.start();
    x.player.setPlaying(false);
    x.observer.render(x.output.data(),2,4);
    check(!x.observer.receipt(),"idle initial callback is not explicit playback pause");
    x.pause();
    const auto first=x.acknowledge();

    x.player.setPlaying(false);
    check(!x.observer.receipt(),"repeated explicit stop invalidates previous pause generation");
    const auto second=x.acknowledge();
    check(first.lease==second.lease && first.pause!=second.pause,"new acknowledged pause is same lease different command");

    // Deterministically inject the completion of a block captured before a
    // contending GUI command. Exact same ack implementation as render().
    const auto oldBlock=QuiescenceFixture::observeCallback(x.observer);
    x.player.setPlaying(true);
    check(!x.observer.receipt(),"resume invalidates synchronously, before audio renders");
    x.player.setPlaying(false);
    QuiescenceFixture::completeCallback(x.observer,oldBlock,x.output.data());
    check(!x.observer.receipt(),"late completion cannot authorize another pause");
    x.acknowledge();

    x.start(); // same endpoint address, same route names, fresh lease only.
    x.pause();
    QuiescenceFixture::completeCallback(x.observer,oldBlock,x.output.data());
    check(!x.observer.receipt(),"old lease cannot ack a re-opened same endpoint");
    const auto rebind=x.acknowledge();
    x.observer.render(x.output.data(),2,0);
    check(!x.observer.receipt(),"zero-length block revokes an earlier valid receipt");
    x.start(); x.pause(); x.acknowledge();
    check(rebind.lease!=first.lease,"explicit reopen uses new lease even with same pointer");

    x.observer.fault();
    check(!x.observer.receipt(),"external route loss revokes valid receipt immediately");
    x.pause();
    x.observer.render(x.output.data(),2,4);
    check(!x.observer.receipt(),"a fault cannot be cleared by UI commands or zero blocks");

    for (unsigned mismatch=0;mismatch<6;++mismatch) {
        x.bind();
        if (mismatch==0) x.observer.didStart(&x.endpoint);
        if (mismatch==1) { x.observer.aboutToStart(&x.other,true,2); x.observer.didStart(&x.endpoint); }
        if (mismatch==2) { x.observer.aboutToStart(&x.endpoint,false,2); x.observer.didStart(&x.endpoint); }
        if (mismatch==3) { x.observer.aboutToStart(&x.endpoint,true,1); x.observer.didStart(&x.endpoint); }
        if (mismatch>=4) {
            x.observer.aboutToStart(&x.endpoint,true,2);
            x.observer.didStart(mismatch==4?&x.other:&x.endpoint);
            if (mismatch==5) x.observer.aboutToStart(&x.endpoint,true,2); // unexpected restart
        }
        x.pause();
        x.observer.render(x.output.data(),2,4);
        check(!x.observer.receipt(),"bad/unseen/restarted native route never qualifies");
    }
    for (unsigned malformed=0;malformed<4;++malformed) {
        x.start(); x.pause();
        if (malformed==0) x.observer.render(x.output.data(),2,0);
        if (malformed==1) x.observer.render(x.output.data(),1,4);
        if (malformed==2) {
            std::array<float*,2> partial{x.left.data(),nullptr};
            x.observer.render(partial.data(),2,4);
        }
        if (malformed==3) {
            // Test the post-render observation without changing the real DSP:
            // a single nonzero frame in any channel must never publish.
            auto state=QuiescenceFixture::observeCallback(x.observer);
            x.left.fill(0.f); x.right.fill(0.f); x.right[3]=.125f;
            QuiescenceFixture::completeCallback(x.observer,state,x.output.data());
        }
        x.observer.render(x.output.data(),2,4);
        check(!x.observer.receipt(),"incomplete, wrong-channel or nonzero block invalidates lease");
    }

    x.start();
    check(x.player.seek(x.waveform.size()-4),"synthetic EOF set");
    x.player.setPlaying(true);
    x.observer.render(x.output.data(),2,4);
    check(!x.player.isPlaying() && x.left[3]!=0.f && !x.observer.receipt(),"EOF bit clears on an audible block without proof");
    x.observer.render(x.output.data(),2,4);
    check(!x.observer.receipt(),"EOF followed by zero blocks still isn't explicit pause");
    x.player.setPlaying(false);
    x.observer.render(x.output.data(),2,4);
    check(!x.observer.receipt(),"stop on already ended unqualified audio still cannot fabricate positive pause");
    x.observer.retire();
    check(!x.observer.receipt(),"retired route cannot be reused");
    std::puts("PASS Analysis-only held output quit protection: file ownership, pause, rewind, EOF, no simulated release");
    std::puts("PASS actual Analysis owner adapter and in-memory player: positive whole-block receipt; reject EOF, a late threaded store after UI change, resume, stale lease, fault, malformed blocks and unknown ownership");
}
