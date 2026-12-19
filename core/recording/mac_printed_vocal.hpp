#pragma once

#include "core/rack/scene.hpp"
#include "core/recording/raw_input_take.hpp"
#include <chrono>
#include <thread>

namespace voxgleam::recording::mac_printed_vocal {

// 32 slots at 48 kHz × 64 frames cover ~42.7 ms. The paired writer
// services the ring on its own non-audio thread, not the 20 Hz GUI poll.
// That headroom is not a deadline promise; overflow always fails closed.
[[nodiscard]] inline bool acceptablePeriod(unsigned rate,unsigned period) noexcept {
    return (rate==44100 || rate==48000) && period>=64 && period<=StemTake::maxFrames;
}

// Start only once the Take and sink have been fully prepared and published,
// before enabling native callbacks. This worker is the ONLY live caller of
// Take::service for a paired take. Keep Take and its owner alive until join;
// close (which also drains) runs only after native quiescence AND this join.
class DrainWorker final {
public:
    [[nodiscard]] bool start(raw_input::Take& take,raw_input::Id lease) noexcept try {
        if (thread_.joinable() || take.phase(lease)!=raw_input::Phase::capturing) return false;
        thread_=std::jthread([&take,lease](std::stop_token stop) {
            using namespace std::chrono_literals;
            while (!stop.stop_requested()) {
                take.service(lease);
                std::this_thread::sleep_for(2ms);
            }
        });
        return true;
    } catch(...) { return false; }
    void requestStop() noexcept { (void)thread_.request_stop(); }
    [[nodiscard]] bool join() noexcept try {
        if (!thread_.joinable()) return true;
        requestStop();
        thread_.join();
        return true;
    } catch(...) { return false; }
private:
    std::jthread thread_;
};


// A resolved built-in vocal strip only. Deliberately no native output, audio
// engine transport, backing, stream or third-party plug-in state in this type.
struct Settings {
    rack::GateSettings gate;
    dsp::Params main;
    std::array<dsp::Eq,2> extra;
    rack::SendDraft sends;
    float voiceGain{};
    bool voiceMute{};

    [[nodiscard]] static std::optional<Settings> fromScene(const rack::scene::Scene& scene) noexcept {
        if (std::ranges::any_of(scene.slots,[](const auto& slot) { return slot && !slot->bypass; }) ||
            !std::isfinite(scene.mic.gain) || scene.mic.gain<0.f || scene.mic.gain>2.f) return {};
        const rack::SendDraft sends{scene.sendSettings,scene.sends};
        if (!sends.valid()) return {};
        return Settings{scene.gate,scene.effects,scene.extraEq,sends,scene.mic.gain,scene.mic.mute};
    }
};

// Prepared once for a single take, owned by that take's input callback
// context. The direct path has no look-ahead or frame queues: gate/biquads/
// dynamics operate on the present sample. Delay/room are additive taps,
// never delays of that path. No post-stop tail is added to either file.
class Processor final {
public:
    [[nodiscard]] bool prepare(unsigned rate,const Settings& s) noexcept {
        rate_=0;
        dsp::Params eq;
        eq.eq=s.extra;
        if (!s.sends.valid() || !std::isfinite(s.voiceGain) || s.voiceGain<0.f || s.voiceGain>2.f ||
            !gate_.configure(rate,s.gate) || !extraEq_.prepare(rate,eq) ||
            !voice_.prepare(rate,s.main) || !sends_.prepare(rate,s.sends.settings)) return false;
        gate_.reset();
        settings_=s;
        rate_=rate;
        return true;
    }
    [[nodiscard]] raw_input::PrintedVocalProcessor binding() noexcept {
        if (!rate_) return {};
        return {rate_,0u,this,[](void* ctx,Samples raw,std::span<float> left,std::span<float> right) noexcept {
            return ctx && static_cast<Processor*>(ctx)->render(raw,left,right);
        }};
    }
private:
    static_assert(StemTake::maxFrames<=rack::Mixer::maxFrames);
    [[nodiscard]] bool render(Samples raw,std::span<float> left,std::span<float> right) noexcept {
        if (!rate_ || raw.empty() || raw.size()!=left.size() ||
            !rack::Mixer::buffersValid({raw,{},{}},{left,right})) return false;
        if (std::ranges::any_of(raw,[](float sample){ return !std::isfinite(sample); })) return false;
        if (settings_.voiceMute) {
            std::ranges::fill(left,0.f);
            std::ranges::fill(right,0.f);
            return true;
        }
        std::ranges::copy(raw,left.begin());
        gate_.process(left);
        extraEq_.process(left.data(),left.size());
        voice_.process(left.data(),left.size());
        auto delayL=std::span(returns_[0]).first(raw.size());
        auto delayR=std::span(returns_[1]).first(raw.size());
        auto roomL=std::span(returns_[2]).first(raw.size());
        auto roomR=std::span(returns_[3]).first(raw.size());
        const auto amount=settings_.sends.amounts;
        rack::SendLevels levels;
        if (amount.enabled && !sends_.process(left,delayL,delayR,roomL,roomR,true,amount.delay,amount.room,levels))
            return false;
        for (std::size_t i=0;i<raw.size();++i) {
            const auto direct=left[i]*settings_.voiceGain;
            left[i]=amount.enabled?direct+delayL[i]+roomL[i]:direct;
            right[i]=amount.enabled?direct+delayR[i]+roomR[i]:direct;
        }
        return true;
    }
    Settings settings_{};
    unsigned rate_{};
    rack::NoiseGate gate_;
    dsp::Chain extraEq_,voice_;
    rack::Sends sends_;
    std::array<std::array<float,StemTake::maxFrames>,4> returns_;
};

} // namespace voxgleam::recording::mac_printed_vocal
