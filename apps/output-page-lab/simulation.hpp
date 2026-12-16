#pragma once
#include "core/routing/independent_output.hpp"
#include "core/routing/output_page_projection.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <memory>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <utility>

namespace voxgleam::output_lab {
namespace r=routing;
namespace p=r::output_page;
namespace x=r::external_sink;
namespace fs=std::filesystem;

// Only the standalone, explicit lab may construct these fake owners. A tick
// interleaves two logical callbacks deterministically on one owner thread;
// no JUCE device, driver, worker thread, network, permission or OBS method.
class Simulation final {
public:
    Simulation() {
        if(!local_.connectQuiescent({source,rate,block,rack::Clock::commonCallback,
                                    true,{true,false},{true,false}}))
            throw std::runtime_error("software local lease could not initialize");
        raw_.fill(-.375f); dry_.fill(-.125f); voice_.fill(.25f);
        backL_.fill(.125f); backR_.fill(-.25f); wetL_.fill(.0625f); wetR_.fill(.125f);
        mixL_.fill(.4375f); mixR_.fill(.125f);
        raw_[13]=-.75f; dry_[21]=-.5f;
        wetL_[21]=.25f; mixL_[21]=.625f;
        observe();
    }
    ~Simulation() {
        // No pending native events exist in this single-threaded model.
        retireExternal(x::Fault::userStopped);
        (void)local_.revoke(source);
        (void)local_.closedAndDrained(source);
        (void)local_.service();
    }
    Simulation(const Simulation&)=delete;
    Simulation& operator=(const Simulation&)=delete;
    [[nodiscard]] p::FixtureOwner& mailbox() noexcept {return mailbox_;}
    [[nodiscard]] bool sourceReady() const noexcept {return local_.canSubmit(source);}
    [[nodiscard]] bool targetReady() const noexcept {return sink_.view().epoch!=0;}
    [[nodiscard]] bool sending() const noexcept {
        const auto s=sink_.view().phase;
        return s==x::Phase::priming || s==x::Phase::sending;
    }
    [[nodiscard]] const fs::path& lastVerifiedPath() const noexcept {return verifiedPath_;}
    [[nodiscard]] bool locationFailed() const noexcept {return folderFailed_;}

    // Separate explicit action. This opens a C++ fake lease only, and never
    // enables Send; the existing panel still requires the Send click.
    void prepareTarget() noexcept {
        if(!sourceReady() || targetReady() || targetGeneration_>=std::numeric_limits<p::Id>::max()-100)
            return;
        ++targetGeneration_;
        observedTarget_={
            {{source,topology,rate,block},
             {x::Platform::windows,{0x56,0x47,0x21},targetGeneration_,targetGeneration_,rate,block},
             true,true,true,true,true,true},
            100+targetGeneration_,true,true,true,true
        };
        const x::Request wanted{observedTarget_.seen.source,observedTarget_.seen.target,{4*block,16*block,250}};
        const auto now=std::chrono::steady_clock::now();
        const auto review=sink_.review(wanted,observedTarget_.seen,now);
        const auto id=sink_.confirmOpen(review,true,observedTarget_.seen,now);
        format_=p::Format::verified; faultWithoutSink_=x::Fault::none; stream_={}; externalMeter_={};
        if(id) {
            subscription_={source,id,topology};
            if(!sink_.openedQuiescent(id,observedTarget_)) drainFaulted();
        } else faultWithoutSink_=x::Fault::unverifiedOpen;
        observe();
    }
    void disconnectTarget() noexcept {
        if(!targetReady()) return;
        retireExternal(x::Fault::targetLost);
        observe();
    }
    void injectFormatFailure() noexcept {
        format_=p::Format::mismatch;
        faultWithoutSink_=x::Fault::unverifiedOpen;
        retireExternal(x::Fault::unverifiedOpen);
        observe();
    }
    void injectClockJump() noexcept { if(sending()) jump_=true; }

    // Limit work per UI timer. It is a time model, not latency or audio
    // performance evidence from a hardware callback. Writing occurs in
    // owner service, never in either of the simulated callback functions.
    void step() {
        commands();
        for(unsigned events=0;events<10;++events) {
            if(!sourceReady()) break;
            if(sending() && nextTarget_<nextSource_) {
                renderTarget();
                nextTarget_+=targetPeriod;
            } else {
                renderSource();
                nextSource_+=sourcePeriod;
            }
            finish();
            drainFaulted();
        }
        finish();
        observe();
    }

private:
    static constexpr p::Id source=31,topology=71;
    static constexpr unsigned rate=48000, block=128;
    static constexpr auto sourceOrigin=(1ull<<38)+11,targetOrigin=(1ull<<41)+29;
    static constexpr auto sourcePeriod=block*1'000'000ull,targetPeriod=block*1'000'180ull;
    using Lane=std::array<float,block>;
    struct Scratch {
        fs::path path;
        Scratch() {
            const auto root=fs::temp_directory_path();
            std::random_device rng;
            for(unsigned i=0;i<4;++i) {
                auto p=root/("voxgleam-output-lab-"+std::to_string(rng())+"-"+std::to_string(rng()));
                if(fs::create_directory(p)) {path=std::move(p); return;}
            }
            throw std::runtime_error("could not reserve isolated fixture directory");
        }
        ~Scratch() {std::error_code e; fs::remove_all(path,e);}
    };
    struct TakeRun {
        p::Id key{},updates{};
        recording::Tracks tracks;
        fs::path destination;
        std::uint64_t count{};
    };

    void chooseFolder() noexcept {
        try {
            if(!scratch_) scratch_=std::make_unique<Scratch>();
            folderFailed_=false;
        } catch (...) {folderFailed_=true;}
    }
    void commands() {
        if(mailbox_.takeCommand(p::Intent::folder)) chooseFolder();
        if(const auto m=mailbox_.takeCommand(p::Intent::monitor);m && m->source==source) {
            controls_.monitor=m->bus;
            controls_.monitorVoice=m->earVoice;
        }
        if(const auto e=mailbox_.takeCommand(p::Intent::stream);e && e->source==source &&
           e->endpoint==subscription_.sinkEpoch) {
            stream_=e->bus;
            if(!e->bus.enabled || e->bus.mute) retireExternal(x::Fault::userStopped);
            else if(sink_.setExternalGain(e->endpoint,e->bus.gain) &&
                    sink_.view().phase==x::Phase::readyMuted) {
                if(sink_.enable(e->endpoint,true,observedTarget_)) {
                    // Both clocks keep their independent frame counters; only
                    // scheduling their next model event starts together.
                    nextTarget_=nextSource_;
                }
            }
        }
        if(const auto t=mailbox_.takeCommand(p::Intent::record);t && t->source==source) begin(*t);
        if(const auto t=mailbox_.takeCommand(p::Intent::stop);t && take_ && t->take==take_->key)
            (void)local_.requestStop(source);
    }
    void begin(const p::Command& c) noexcept {
        if(take_) return;
        try {
            if(scratch_) {
                auto dest=scratch_->path/("take-"+std::to_string(c.take));
                const auto started=local_.requestTake(source,dest,c.tracks);
                if(started.result==r::TakeStart::requested) {
                    take_=TakeRun{c.take,0,c.tracks,std::move(dest),0};
                    verifiedPath_.clear();
                    return;
                }
                (void)mailbox_.observe(p::Take{1,c.take,source,p::TakeState::failed,c.tracks,
                                              0,0,0,started.writer,false});
                return;
            }
        } catch(...) {}
        (void)mailbox_.observe(p::Take{1,c.take,source,p::TakeState::failed,c.tracks,
                                      0,0,0,recording::TakeStatus::openFailed,false});
    }

    void renderSource() noexcept {
        const auto frame=sourceOrigin+sourceBlocks_*block;
        const r::GraphBlock b{frame,block,{voice_,backL_,backR_,wetL_,wetR_,raw_},dry_,{mixL_,mixR_}};
        const auto hit=graph_.renderSource({source,topology,{frame,true,false},b},{{earL_,earR_},{}},
                                           controls_,subscription_);
        ++sourceBlocks_;
        monitorMeter_=hit.local.usable()?hit.local.buses.monitor:r::BusMeter{};
        if(take_ && hit.local.usable() && hit.local.take==r::TakePhase::capturing) {
            take_->count+=block;
            (void)mailbox_.observe(p::Take{++take_->updates,take_->key,source,p::TakeState::recording,
                                          take_->tracks,0,0,take_->count,recording::TakeStatus::capturing,false});
        }
    }
    void renderTarget() noexcept {
        const auto hit=graph_.renderExternal(subscription_,
            {subscription_.sinkEpoch,observedTarget_.nativeHandle,
             {targetOrigin+targetBlocks_*block,true,std::exchange(jump_,false)},{targetL_,targetR_}});
        ++targetBlocks_;
        externalMeter_={};
        if(hit.use==x::Disposition::audio && graph_.maySubmitExternal(subscription_)) {
            float peak=0.f;
            for(unsigned i=0;i<block;++i)
                peak=std::max(peak,std::max(std::abs(targetL_[i]),std::abs(targetR_[i])));
            externalMeter_={true,peak,false};
        }
    }
    void retireExternal(x::Fault fault) noexcept {
        if(subscription_) (void)sink_.revoke(subscription_.sinkEpoch,fault);
        drainFaulted();
    }
    void drainFaulted() noexcept {
        if(!subscription_ || sink_.view().phase!=x::Phase::needsDrain) return;
        const x::CloseProof closed{subscription_.sinkEpoch,observedTarget_.nativeHandle,
                                  observedTarget_.seen.target,x::fifo::CloseAck::closedAndDrained,
                                  false,true,true};
        if(sink_.closeQuiescent(closed)) subscription_={};
        externalMeter_={}; stream_={}; jump_=false;
    }

    bool rawProof(const TakeRun& t,std::uint64_t frames) const noexcept {
        if(!t.tracks.raw) return false;
        try {
            const app::detail::WavSource wav(t.destination/"raw.wav");
            return wav.info.channels==1 && wav.info.bits==24 && wav.info.format==1 &&
                   wav.info.sampleRate==rate && wav.info.totalFrames==frames;
        } catch(...) {return false;}
    }
    void finish() {
        const auto done=local_.service();
        if(!done || !take_) return;
        auto s=done->writer.status;
        const bool raw=s==recording::TakeStatus::published && rawProof(*take_,done->writer.frames);
        if(s==recording::TakeStatus::published && take_->tracks.raw && !raw)
            s=recording::TakeStatus::writeFailed;
        const auto good=s==recording::TakeStatus::published;
        const auto state=good?p::TakeState::saved:s==recording::TakeStatus::noFrames?
                       p::TakeState::noFrames:p::TakeState::failed;
        if(mailbox_.observe(p::Take{++take_->updates,take_->key,source,state,take_->tracks,
                                   good?done->firstFrame:0,good?done->endFrame:0,
                                   good?done->writer.frames:0,s,raw}) && good)
            verifiedPath_=std::move(take_->destination);
        take_.reset();
    }
    void observe() noexcept {
        (void)mailbox_.observe(p::Local{++revision_,source,rate,sourceReady(),sourceReady(),
                                         bool(scratch_),controls_.monitor,controls_.monitorVoice,monitorMeter_});
        auto transport=sink_.view();
        if(!transport.epoch && faultWithoutSink_!=x::Fault::none) transport.reason=faultWithoutSink_;
        (void)mailbox_.observe(p::External{++revision_,source,format_,transport,stream_,externalMeter_});
    }

    p::FixtureOwner mailbox_;
    r::TakeGraph local_;
    x::Sink sink_;
    r::IndependentOutput graph_{local_,sink_};
    r::DualControls controls_;
    r::BusControls stream_;
    r::BusMeter monitorMeter_,externalMeter_;
    x::OpenFacts observedTarget_;
    r::ExternalSubscription subscription_;
    p::Format format_{};
    x::Fault faultWithoutSink_{};
    p::Id revision_{},targetGeneration_{};
    std::uint64_t sourceBlocks_{},targetBlocks_{},nextSource_{},nextTarget_{};
    bool jump_{},folderFailed_{};
    Lane raw_{},dry_{},voice_{},backL_{},backR_{},wetL_{},wetR_{},mixL_{},mixR_{},earL_{},earR_{},targetL_{},targetR_{};
    std::unique_ptr<Scratch> scratch_;
    std::optional<TakeRun> take_;
    fs::path verifiedPath_;
};

} // namespace voxgleam::output_lab
