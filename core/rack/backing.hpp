#pragma once
#include "core/rack/mixer.hpp"
#include <cmath>
#include <cstdint>
#include <numbers>
#include <optional>
#include <stop_token>
#include <vector>

namespace voxgleam::rack {

// Off-callback staging only; no filesystem or output ownership.
struct BackingAudio {
    unsigned rate{};
    std::vector<float> left, right;
};
inline constexpr std::size_t backingLimitFrames=48000ULL*300;
inline std::optional<BackingAudio> prepareBacking(std::span<const float> left,
    std::span<const float> right, unsigned sourceRate, unsigned deviceRate, std::stop_token stop={}) {
    const auto supported=[](unsigned r) { return r==44100 || r==48000; };
    if (stop.stop_requested() || !supported(sourceRate) || !supported(deviceRate) ||
        left.empty() || left.size()>300ULL*sourceRate || (!right.empty() && right.size()!=left.size()))
        return {};
    const auto count=(std::uint64_t(left.size())*deviceRate+sourceRate/2)/sourceRate;
    if (!count || count>backingLimitFrames) return {};
    constexpr int taps=32;
    constexpr auto pi=std::numbers::pi_v<double>;
    const double increment=double(sourceRate)/deviceRate;
    const double cutoff=.46*std::min(1.0,double(deviceRate)/sourceRate);
    BackingAudio result{deviceRate,std::vector<float>(count),std::vector<float>(count)};
    const auto safe=[](float x) -> double {return std::isfinite(x)?x:0.f;};
    const auto r=right.empty()?left:right; // file may be mono; explicit duplication during staging.
    for (std::size_t i=0;i<count;++i) {
        if (i%1024==0 && stop.stop_requested()) return {};
        if (sourceRate==deviceRate) {
            result.left[i]=static_cast<float>(safe(left[i]));
            result.right[i]=static_cast<float>(safe(r[i]));
            continue;
        }
        const double where=double(i)*increment;
        const auto middle=static_cast<std::int64_t>(where);
        double gain=0, l=0, z=0;
        for (int k=1-taps/2;k<=taps/2;++k) {
            const auto index=middle+k;
            const double distance=where-double(index);
            const double x=distance/(taps*.5);
            if (std::abs(x)>=1) continue;
            const double window=.42+.5*std::cos(pi*x)+.08*std::cos(2*pi*x);
            const double coeff=window*(std::abs(distance)<1e-12
                ?2*cutoff:std::sin(2*pi*cutoff*distance)/(pi*distance));
            const auto clamped=static_cast<std::size_t>(std::clamp<std::int64_t>(index,0,static_cast<std::int64_t>(left.size()-1)));
            l+=coeff*safe(left[clamped]); z+=coeff*safe(r[clamped]); gain+=coeff;
        }
        const auto bounded=[](double x){return static_cast<float>(std::clamp(x,-8.,8.));};
        if (gain>.1) {result.left[i]=bounded(l/gain); result.right[i]=bounded(z/gain);}
    }
    if (stop.stop_requested()) return {};
    return result;
}

struct BackingBlock { bool ok{}; std::size_t produced{}; };
class BackingTransport final {
public:
    // The source owner keeps its immutable staging buffer alive until detach.
    // Single owner; marshal transport commands before processing a block.
    bool attach(BackingAudio&&,unsigned) = delete;
    bool attach(const BackingAudio&&,unsigned) = delete;
    bool attach(const BackingAudio& b,unsigned deviceRate) noexcept {
        detach();
        if ((deviceRate!=44100 && deviceRate!=48000) || b.rate!=deviceRate || b.left.empty() ||
            b.left.size()!=b.right.size() || b.left.size()>backingLimitFrames) return false;
        file_=&b;
        end_=b.left.size();
        return true;
    }
    void detach() noexcept { file_=nullptr; start_=end_=pos_=0; looping_=playing_=false; }
    bool range(std::size_t start,std::size_t end,bool looping) noexcept {
        if (!file_ || start>=end || end>file_->left.size()) return false;
        start_=start; end_=end; looping_=looping;
        if (pos_<start_||pos_>=end_) {pos_=start_;playing_=false;}
        return true;
    }
    bool seek(std::size_t to) noexcept {
        if (!file_ || to<start_ || to>=end_) return false;
        pos_=to; return true;
    }
    bool play() noexcept {
        if (!file_ || pos_>=end_) return false;
        playing_=true; return true;
    }
    void pause() noexcept { playing_=false; }
    void stop() noexcept {pause();pos_=start_;}
    std::size_t position() const noexcept {return pos_;}
    bool playing() const noexcept {return playing_;}
    BackingBlock produce(std::span<float> left,std::span<float> right) noexcept {
        const auto overlap=[](std::span<const float> a,std::span<const float> b) {
            const std::less<const float*> before;
            return !a.empty()&&!b.empty()&&before(a.data(),b.data()+b.size())&&before(b.data(),a.data()+a.size());
        };
        if (left.empty() || left.size()!=right.size() || left.size()>Mixer::maxFrames || overlap(left,right) ||
            (file_&&(overlap(left,file_->left)||overlap(left,file_->right)||overlap(right,file_->left)||overlap(right,file_->right)))) {
            pause(); return {};
        }
        std::fill(left.begin(),left.end(),0.f);
        std::fill(right.begin(),right.end(),0.f);
        std::size_t n=0;
        while (playing_ && n<left.size()) {
            left[n]=file_->left[pos_]; right[n]=file_->right[pos_];
            ++n;
            if (++pos_==end_) {if(looping_) pos_=start_; else pause();}
        }
        return {true,n};
    }
private:
    const BackingAudio* file_{};
    std::size_t start_{},end_{},pos_{};
    bool looping_{},playing_{};
};
}
