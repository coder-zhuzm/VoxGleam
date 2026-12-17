#pragma once
#include "core/rack/mixer.hpp"
#include <array>
#include <cstdint>
#include <limits>

namespace voxgleam::rack {
// Wet-only mono-send effects pair. Processing and parameter changes belong to
// one serialized audio owner. Devices, dry mix and final protection are separate.
struct SendSettings {
    unsigned delayMs{220};
    float delayFeedback{.32f}, roomFeedback{.52f};
};
struct SendLevels { float delay{}, room{}; bool armed{}; };

inline constexpr unsigned minDelayMs=20,maxDelayMs=750;
inline constexpr float maxDelayFeedback=.65f,maxRoomFeedback=.70f;
[[nodiscard]] inline bool validSendGain(float x,float max) noexcept {
    return std::isfinite(x) && x>=0 && x<=max;
}
[[nodiscard]] inline bool validSendSettings(SendSettings s) noexcept {
    return s.delayMs>=minDelayMs && s.delayMs<=maxDelayMs &&
           validSendGain(s.delayFeedback,maxDelayFeedback) && validSendGain(s.roomFeedback,maxRoomFeedback);
}

class Sends final {
    struct Cell { float value{}; std::uint64_t epoch{}; };
    template<std::size_t Capacity> struct Line {
        std::array<Cell,Capacity> buffer{};
        std::size_t length{1}, cursor{};
        float filter{};
        void clear() noexcept { cursor=0; filter=0; }
        float tick(float input,float feedback,float damping,std::uint64_t epoch) noexcept {
            auto& cell=buffer[cursor];
            const float prior=cell.epoch==epoch?cell.value:0.f;
            filter+=damping*(prior-filter);
            if (std::abs(filter)<1e-20f) filter=0;
            cell={std::clamp(input+filter*feedback,-2.f,2.f),epoch};
            if (++cursor==length) cursor=0;
            return prior;
        }
    };
public:
    bool prepare(unsigned rate, SendSettings s={}) noexcept {
        if ((rate!=44100 && rate!=48000) || !validSendSettings(s)) {
            prepared_=false; stop(); return false;
        }
        settings_=s;
        delay_.length=rate*s.delayMs/1000;
        constexpr unsigned taps[]{23,31,37,43};
        for (unsigned i=0;i<4;++i) room_[i].length=rate*taps[i]/1000;
        stop();
        prepared_=epoch_!=0;
        return prepared_;
    }
    void stop() noexcept {
        armed_=false;
        // Epoch invalidation drops old echoes immediately without a memory
        // clear proportional to the delay size in the audio callback.
        if (epoch_==std::numeric_limits<std::uint64_t>::max()) epoch_=0;
        else if (epoch_) ++epoch_;
        delay_.clear();
        for (auto& line:room_) line.clear();
    }
    bool process(std::span<const float> mono,
                 std::span<float> delayL,std::span<float> delayR,
                 std::span<float> roomL,std::span<float> roomR,
                 bool enable,float delaySend,float roomSend,SendLevels& levels) noexcept {
        levels={};
        const auto n=mono.size();
        std::array<std::span<const float>,5> buffers{mono,delayL,delayR,roomL,roomR};
        const std::less<const float*> before;
        if(!n || n>Mixer::maxFrames) {if(armed_)stop();return false;}
        for(std::size_t i=0;i<buffers.size();++i) {
            if(buffers[i].size()!=n) {if(armed_)stop();return false;}
            for(std::size_t k=0;k<i;++k)
                if(before(buffers[i].data(),buffers[k].data()+n)&&before(buffers[k].data(),buffers[i].data()+n)){
                    if(armed_)stop();
                    return false;
                }
        }
        const auto silence=[&]{
            for(auto out:{delayL,delayR,roomL,roomR}) std::fill(out.begin(),out.end(),0.f);
            if(armed_)stop();
        };
        if (!enable || !prepared_ || !epoch_) {silence();return true;}
        if (!validSendGain(delaySend,1.f) || !validSendGain(roomSend,1.f)) {silence();return false;}
        armed_=levels.armed=true;
        for(std::size_t i=0;i<n;++i) {
            const auto dry=std::isfinite(mono[i])?std::clamp(mono[i],-1.f,1.f):0.f;
            const auto echo=delay_.tick(dry*delaySend,settings_.delayFeedback,.65f,epoch_)*.5f;
            delayL[i]=delayR[i]=echo;
            const auto feed=dry*roomSend;
            const auto a=room_[0].tick(feed,settings_.roomFeedback,.26f,epoch_);
            const auto b=room_[1].tick(feed,settings_.roomFeedback,.29f,epoch_);
            const auto c=room_[2].tick(feed,settings_.roomFeedback,.24f,epoch_);
            const auto d=room_[3].tick(feed,settings_.roomFeedback,.31f,epoch_);
            roomL[i]=.21f*a+.18f*c;
            roomR[i]=.21f*b+.18f*d;
            levels.delay=std::max(levels.delay,std::abs(echo));
            levels.room=std::max({levels.room,std::abs(roomL[i]),std::abs(roomR[i])});
        }
        return true;
    }
private:
    Line<36000> delay_;
    std::array<Line<2064>,4> room_;
    SendSettings settings_;
    bool prepared_{},armed_{};
    std::uint64_t epoch_{1};
};
}
