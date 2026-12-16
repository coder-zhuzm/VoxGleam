#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <span>

namespace voxgleam::rack::async_clock {

// Isolated two-lane CAPTURE FIFO; both lanes have the same capture clock.
// Output is an aligned DSP input at the independent render clock, not an
// endpoint, mix, monitor bus or stream bus. Never claims clock coherence.
using Epoch = std::uint64_t;
struct Budget {
    unsigned captureRate{}, renderRate{}, captureMax{}, renderFrames{};
    unsigned targetFill{}, maxFill{}; // capture frames, not end-to-end latency
    unsigned maxPpm{};               // absolute allowed fractional correction
    [[nodiscard]] constexpr std::uint64_t queueBudgetUs() const noexcept {
        return captureRate ? (1'000'000ULL*maxFill + captureRate-1)/captureRate : 0;
    }
};
struct Stamp {
    std::uint64_t firstFrame{}; // first frame on this endpoint's own monotonic timeline
    bool known{}, discontinuity{}; // never assume a valid device timeline from nominal rate
};
struct Input { std::span<const float> left, right; };
struct Output { std::span<float> left, right; };
enum class Code : std::uint8_t {
    stale, accepted, priming, ready, stopped, badBuffer, badSamples,
    invalidClock, overflow, underflow
};
enum class CloseAck { unknown, failed, closedAndDrained };
struct Render {
    Code code{Code::stale};
    // False: shape/alias was unsafe even to clear. Always drop this block.
    // True + not ready: known zeroes, never submit any previously ready audio.
    bool outputKnown{};
};
struct Metrics {
    unsigned buffered{}, peakBuffered{};
    int correctionPpm{}; // occupancy servo adjustment, NOT measured device ppm
    std::uint64_t capturedFrames{}, renderedFrames{};
    unsigned overruns{}, underruns{};
    Code state{Code::stale}; // accepted while armed; otherwise first latched reason
};

// One native producer calls push(); a different single render owner calls
// pull(). Caller owns disjoint, live input and output buffers: no input may
// alias concurrently written output storage. No blocking, allocation or
// retries in either callback. IEEE-compliant floating point is required.
// A serialized owner configures/closes only with BOTH callbacks + native
// events joined. reportStop() and accepts() are callable from any thread.
// Check accepts(epoch) again at the backend's final submission boundary under
// its own stop/close ownership. Revocation can't retract submitted samples.
class Bridge final {
public:
    static constexpr unsigned capacity=4096, maxPacket=512;

    [[nodiscard]] bool configureQuiescent(Epoch epoch,Budget b) noexcept {
        if (bound_ || !epoch || epoch<=lastEpoch_ || epoch>(std::numeric_limits<Epoch>::max()>>bits) ||
            !valid(b)) return false;
        // No clear of the whole ring needed: reset positions, and a producer
        // must publish fresh samples in this generation before any are read.
        budget_=b;
        read_.store(0,std::memory_order_relaxed);
        write_.store(0,std::memory_order_relaxed);
        captured_.store(0,std::memory_order_relaxed);
        rendered_.store(0,std::memory_order_relaxed);
        peak_.store(0,std::memory_order_relaxed);
        ppm_.store(0,std::memory_order_relaxed);
        underruns_.store(0,std::memory_order_relaxed);
        overruns_.store(0,std::memory_order_relaxed);
        capture_={}; output_={}; fractional_=0; primingFrames_=0;
        running_=false; filtered_=integral_=0;
        lastEpoch_=bound_=epoch;
        gate_.store(pack(epoch,Code::accepted),std::memory_order_release);
        return true;
    }
    [[nodiscard]] bool accepts(Epoch epoch) const noexcept {
        return validEpoch(epoch) && gate_.load(std::memory_order_acquire)==pack(epoch,Code::accepted);
    }
    bool reportStop(Epoch epoch) noexcept { return trip(epoch,Code::stopped); }
    [[nodiscard]] bool closeQuiescent(Epoch epoch,CloseAck ack) noexcept {
        if (!epoch || epoch!=bound_ || accepts(epoch) || ack!=CloseAck::closedAndDrained) return false;
        bound_=0;
        // The old gate/first failure remains observable until a new epoch.
        return true;
    }
    [[nodiscard]] Metrics metrics() const noexcept {
        // Advisory only: independent counters, not a transactional snapshot.
        // Reading write then read may see a render newer than that write.
        const auto w=write_.load(std::memory_order_acquire);
        const auto r=read_.load(std::memory_order_acquire);
        return {w>=r?static_cast<unsigned>(std::min<Epoch>(w-r,capacity)):0u,
            peak_.load(std::memory_order_relaxed),ppm_.load(std::memory_order_relaxed),
            captured_.load(std::memory_order_relaxed),rendered_.load(std::memory_order_relaxed),
            overruns_.load(std::memory_order_relaxed),underruns_.load(std::memory_order_relaxed),
            static_cast<Code>(gate_.load(std::memory_order_acquire)&mask)};
    }

    [[nodiscard]] Code push(Epoch epoch,Stamp stamp,Input in) noexcept {
        if (!accepts(epoch)) return Code::stale;
        const auto n=in.left.size();
        if (!n || n>budget_.captureMax || n!=in.right.size()) return fail(epoch,Code::badBuffer);
        if (!advance(capture_,stamp,n)) return fail(epoch,Code::invalidClock);
        const auto w=write_.load(std::memory_order_relaxed);
        const auto r=read_.load(std::memory_order_acquire);
        if (n>std::numeric_limits<Epoch>::max()-w || w-r+n>budget_.maxFill)
            return fail(epoch,Code::overflow);
        for (std::size_t i=0;i<n;++i) {
            const auto l=in.left[i], rr=in.right[i];
            // Headroom but reject NaN, inf, and unsafe magnitudes before publication.
            if (!(std::abs(l)<=8.f && std::abs(rr)<=8.f)) return fail(epoch,Code::badSamples);
            frames_[(w+i)&(capacity-1)]={l,rr};
        }
        if (!accepts(epoch)) return Code::stale;
        write_.store(w+n,std::memory_order_release);
        captured_.store(w+n,std::memory_order_relaxed);
        const auto depth=static_cast<unsigned>(w+n-r);
        if (depth>peak_.load(std::memory_order_relaxed)) peak_.store(depth,std::memory_order_relaxed);
        return Code::accepted;
    }

    [[nodiscard]] Render pull(Epoch epoch,Stamp stamp,Output out) noexcept {
        const auto n=out.left.size();
        if (n!=out.right.size() || n>maxPacket || overlap(out.left,out.right))
            return {fail(epoch,Code::badBuffer),false};
        const auto clear=[&](Code c) noexcept {
            std::fill(out.left.begin(),out.left.end(),0.f);
            std::fill(out.right.begin(),out.right.end(),0.f);
            return Render{c,true};
        };
        if (!accepts(epoch)) return clear(Code::stale);
        if (n!=budget_.renderFrames) return clear(fail(epoch,Code::badBuffer));
        if (!advance(output_,stamp,n)) return clear(fail(epoch,Code::invalidClock));
        const auto r=read_.load(std::memory_order_relaxed);
        const auto w=write_.load(std::memory_order_acquire);
        const auto depth=w-r;
        if (!running_) {
            if (depth<budget_.targetFill) {
                primingFrames_+=static_cast<unsigned>(n);
                if (primingFrames_>=budget_.renderRate/2)
                    return clear(fail(epoch,Code::underflow));
                return clear(Code::priming);
            }
            running_=true;
        }
        const double dt=static_cast<double>(n)/budget_.renderRate;
        const double limit=budget_.maxPpm;
        const double e=static_cast<double>(depth)-static_cast<double>(fractional_)/one-budget_.targetFill;
        filtered_+=(e-filtered_)*dt/(0.5+dt);
        // Slow PI feedback on occupancy; filtered queue depth rejects packet
        // cadence jitter. Integral windup and total correction are bounded.
        integral_=std::clamp(integral_+0.30*dt*filtered_,-limit,limit);
        const double ppm=std::clamp(3.0*filtered_+integral_,-limit,limit);
        const auto step=static_cast<Epoch>(static_cast<double>(one)*(1.0+ppm*0.000001));
        auto phase=fractional_;
        const auto end=phase+n*step;
        const auto last=end-step;
        // One sample of interpolation lookahead. Never consume or produce a
        // partial block, even if only the last interpolation tap is missing.
        const auto needed=std::max(end>>phaseBits,(last>>phaseBits)+2);
        if (needed>depth) return clear(fail(epoch,Code::underflow));
        for (std::size_t i=0;i<n;++i) {
            const auto at=r+(phase>>phaseBits);
            const auto a=frames_[at&(capacity-1)], b=frames_[(at+1)&(capacity-1)];
            const auto t=static_cast<float>(phase&(one-1))/static_cast<float>(one);
            out.left[i]=a.left+(b.left-a.left)*t;
            out.right[i]=a.right+(b.right-a.right)*t;
            phase+=step;
        }
        fractional_=end&(one-1);
        read_.store(r+(end>>phaseBits),std::memory_order_release);
        if (!accepts(epoch)) return clear(Code::stale);
        ppm_.store(static_cast<int>(std::round(ppm)),std::memory_order_relaxed);
        rendered_.fetch_add(n,std::memory_order_relaxed);
        return {Code::ready,true};
    }

private:
    static_assert(std::atomic<Epoch>::is_always_lock_free && std::atomic<unsigned>::is_always_lock_free &&
                  std::atomic<int>::is_always_lock_free);
    static_assert((capacity&(capacity-1))==0);
    static constexpr unsigned bits=4, phaseBits=32;
    static constexpr Epoch mask=(Epoch{1}<<bits)-1, one=Epoch{1}<<phaseBits;
    static_assert(static_cast<Epoch>(Code::underflow)<=mask);
    struct Frame { float left{},right{}; };
    struct Timeline { bool seen{}; Epoch next{}; };
    static constexpr Epoch pack(Epoch epoch,Code state) noexcept {
        return (epoch<<bits)|static_cast<Epoch>(state);
    }
    static constexpr bool validEpoch(Epoch epoch) noexcept {
        return epoch && epoch<=(std::numeric_limits<Epoch>::max()>>bits);
    }
    static constexpr bool valid(Budget b) noexcept {
        // This bounded linear interpolator is ONLY for slow clock drift.
        // Unequal nominal rates require a separate bandlimited converter.
        return (b.captureRate==44100 || b.captureRate==48000) &&
            b.captureRate==b.renderRate && b.captureMax && b.captureMax<=maxPacket &&
            (b.renderFrames==128 || b.renderFrames==256) && b.maxFill<=capacity &&
            b.targetFill>=2*b.renderFrames && b.targetFill<=b.maxFill &&
            b.maxFill-b.targetFill>=std::max(b.captureMax,b.renderFrames) &&
            b.maxPpm>0 && b.maxPpm<=250;
    }
    static bool advance(Timeline& timeline,Stamp s,std::size_t frames) noexcept {
        if (!s.known || s.discontinuity || s.firstFrame>std::numeric_limits<Epoch>::max()-frames ||
            (timeline.seen && s.firstFrame!=timeline.next)) return false;
        timeline={true,s.firstFrame+frames};
        return true;
    }
    static bool overlap(std::span<const float> a,std::span<const float> b) noexcept {
        const std::less<const float*> before;
        return !a.empty() && !b.empty() && before(a.data(),b.data()+b.size()) &&
            before(b.data(),a.data()+a.size());
    }
    bool trip(Epoch id,Code why) noexcept {
        if (!validEpoch(id)) return false;
        auto expected=pack(id,Code::accepted);
        return gate_.compare_exchange_strong(expected,pack(id,why),std::memory_order_acq_rel);
    }
    Code fail(Epoch id,Code why) noexcept {
        if (trip(id,why)) {
            if (why==Code::overflow) overruns_.fetch_add(1,std::memory_order_relaxed);
            if (why==Code::underflow) underruns_.fetch_add(1,std::memory_order_relaxed);
        }
        return why;
    }

    std::array<Frame,capacity> frames_{};
    alignas(64) std::atomic<Epoch> write_{0};
    alignas(64) std::atomic<Epoch> read_{0};
    std::atomic<Epoch> gate_{0},captured_{0},rendered_{0};
    std::atomic<unsigned> peak_{0},overruns_{0},underruns_{0};
    std::atomic<int> ppm_{0};
    Budget budget_{};
    Epoch bound_{},lastEpoch_{};
    Timeline capture_{},output_{};
    Epoch fractional_{};
    unsigned primingFrames_{};
    bool running_{};
    double filtered_{},integral_{};
};

} // namespace voxgleam::rack::async_clock
