#pragma once
#include "core/rack/mixer.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <numbers>
#include <span>

namespace voxgleam::routing::external_rate {

using Id=std::uint64_t;
struct Plan {
    Id epoch{};
    unsigned sourceRate{}, convertedRate{};
    std::uint64_t firstSource{}, firstConverted{};
};
struct SourceStamp {std::uint64_t first{}; bool known{}, discontinuity{};};
struct StereoIn {std::span<const float> left,right;};
struct StereoOut {std::span<float> left,right;};
enum class State : Id {
    idle, active, flushed, revoked, badTimeline, badShape, badSample, noSpace, range
};
enum class Status { held, converted, flushed, rejected };
struct Packet {
    Status status{Status::rejected};
    State state{State::idle};
    std::uint64_t first{}; // target nominal-rate SOURCE time, never the sink callback's clock
    unsigned frames{}, peakLimited{};
    bool outputKnown{}; // false: unsafe buffers; do not read or submit them
    [[nodiscard]] bool ready() const noexcept {
        return outputKnown && frames && (status==Status::converted || status==Status::flushed);
    }
};
struct Counters {
    State state{State::idle};
    std::uint64_t sourceFrames{}, convertedFrames{};
};

// Fixed rational bandlimited conversion of an explicitly authorized EXTERNAL
// stereo copy. This is not a PLL, drift compensator, voice/archival stage,
// device owner or alternate route. Ordinary mismatched-rate routing still
// refuses; an adapter must explicitly opt in and feed the converted copy to
// the existing separate equal-nominal drift FIFO.
//
// Threading: a serialized owner calls prepare/close only with the source
// callback and its native events detached/drained. A single callback calls
// push/flush. revoke/maySubmit/counters are safe from other threads. The
// adapter must check packet.ready() and maySubmit() again at its handoff;
// revocation cannot take back already handed-off blocks.
class Converter final {
public:
    static constexpr unsigned taps=64, lookahead=taps/2;
    static constexpr unsigned maxInput=256, maxOutput=(maxInput*160u+146u)/147u;
    static constexpr float ceiling=rack::Mixer::ceiling;

    [[nodiscard]] static constexpr bool supports(unsigned input,unsigned output) noexcept {
        return (input==44100 && output==48000) || (input==48000 && output==44100);
    }
    // Cold: builds the windowed-sinc table (trigonometry here only).
    bool prepareQuiescent(const Plan& wanted) noexcept {
        if (bound_ || !wanted.epoch || wanted.epoch<=last_ ||
            wanted.epoch>(std::numeric_limits<Id>::max()>>bits) ||
            !supports(wanted.sourceRate,wanted.convertedRate)) return false;
        divisor_=wanted.convertedRate==48000?160u:147u;
        increment_=wanted.sourceRate==48000?160u:147u;
        coefficients(wanted.sourceRate,wanted.convertedRate);
        plan_=wanted;
        inputCount_=outputCount_=center_=0;
        fraction_=0;
        // Old ring storage is never read: every non-padding span is from
        // this generation and is populated before its output can be emitted.
        observedIn_.store(0,std::memory_order_relaxed);
        observedOut_.store(0,std::memory_order_relaxed);
        bound_=last_=wanted.epoch;
        gate_.store(pack(bound_,State::active),std::memory_order_release);
        return true;
    }
    [[nodiscard]] bool maySubmit(Id id) const noexcept {
        const auto s=state(id);
        return s==State::active || s==State::flushed;
    }
    bool revoke(Id id) noexcept {
        auto w=gate_.load(std::memory_order_acquire);
        // The callback has only one forward transition (active -> flushed).
        // If it wins, explicitly revoke the completed-but-not-submitted tail.
        for(unsigned j=0;j<2;++j) {
            if(!id || (w>>bits)!=id || (decode(w)!=State::active && decode(w)!=State::flushed))
                return false;
            if(gate_.compare_exchange_strong(w,pack(id,State::revoked),std::memory_order_acq_rel))
                return true;
        }
        return false;
    }
    bool closeQuiescent(Id id,bool producerAndEventsDrained) noexcept {
        if(!id || id!=bound_ || !producerAndEventsDrained || maySubmit(id)) return false;
        bound_=0;
        return true;
    }
    [[nodiscard]] Counters counters() const noexcept {
        // Advisory, rather than a transaction or device/OBS receipt.
        return {decode(gate_.load(std::memory_order_acquire)),
                observedIn_.load(std::memory_order_relaxed),observedOut_.load(std::memory_order_relaxed)};
    }

    [[nodiscard]] Packet push(Id id,SourceStamp since,StereoIn in,StereoOut out) noexcept {
        if (!safeOutput(out,in)) return reject(id,State::badShape,out,false);
        if (state(id)!=State::active) return silence(id,out);
        const auto n=in.left.size();
        if (!n || n!=in.right.size() || n>maxInput)
            return reject(id,State::badShape,out);
        if (!since.known || since.discontinuity || since.first!=plan_.firstSource+inputCount_)
            return reject(id,State::badTimeline,out);
        const auto next=inputCount_+n;
        const auto limit=maxTimeline;
        if(next>limit || next>std::numeric_limits<Id>::max()-plan_.firstSource ||
           targetCount(next)>std::numeric_limits<Id>::max()-plan_.firstConverted)
            return reject(id,State::range,out);
        // Number of output times k*increment/divisor with their entire FIR right wing present.
        const auto readyCount=targetCount(next>lookahead?next-lookahead:0);
        const auto count=readyCount-outputCount_;
        if (count>out.left.size()) return reject(id,State::noSpace,out);
        for(std::size_t i=0;i<n;++i)
            if (!good(in.left[i]) || !good(in.right[i])) return reject(id,State::badSample,out);

        // Reserve the whole input/output before writing either. One bounded
        // packet cannot push the earliest still-needed FIR tap off the ring.
        for(std::size_t i=0;i<n;++i) {
            const auto pos=(inputCount_+i)&ringMask;
            ring_[pos]={in.left[i],in.right[i]};
        }
        inputCount_=next;
        const auto start=plan_.firstConverted+outputCount_;
        const auto limited=generate(static_cast<unsigned>(count),out);
        if(state(id)!=State::active) return silence(id,out);
        seen();
        return {count?Status::converted:Status::held,State::active,start,
                static_cast<unsigned>(count),limited,true};
    }

    // An orderly, explicitly confirmed half-open source interval. The
    // finite filter uses zero input outside that interval and emits only
    // nominal sample positions inside it. On a gap/disconnect, revoke
    // instead; no replay, automatic resume or synthetic end-of-take signal.
    [[nodiscard]] Packet flush(Id id,std::uint64_t endSourceExclusive,StereoOut out) noexcept {
        if(!safeOutput(out,{})) return reject(id,State::badShape,out,false);
        if(state(id)!=State::active) return silence(id,out);
        if(endSourceExclusive!=plan_.firstSource+inputCount_)
            return reject(id,State::badTimeline,out);
        const auto count=targetCount(inputCount_)-outputCount_;
        if(count>out.left.size()) return reject(id,State::noSpace,out);
        const auto start=plan_.firstConverted+outputCount_;
        const auto limited=generate(static_cast<unsigned>(count),out);
        auto expected=pack(id,State::active);
        if(!gate_.compare_exchange_strong(expected,pack(id,State::flushed),std::memory_order_acq_rel) ||
           !maySubmit(id)) return silence(id,out);
        seen();
        return {Status::flushed,State::flushed,start,static_cast<unsigned>(count),limited,true};
    }

private:
    struct Frame {float left{},right{};};
    static constexpr unsigned bits=4, ringSize=512, ringMask=ringSize-1, phases=160;
    static constexpr std::uint64_t maxTimeline=std::numeric_limits<std::uint64_t>::max()/256;
    static_assert(std::atomic<Id>::is_always_lock_free);
    static_assert((ringSize&ringMask)==0 && ringSize>maxInput+taps+2);
    static_assert(Id(State::range)<(Id{1}<<bits));
    using Read=std::span<const float>;
    static State decode(Id word) noexcept {return State(word&((Id{1}<<bits)-1));}
    static Id pack(Id id,State s) noexcept {return (id<<bits)|Id(s);}
    State state(Id id) const noexcept {
        const auto word=gate_.load(std::memory_order_acquire);
        return id && (word>>bits)==id?decode(word):State::idle;
    }
    static bool overlap(Read a,Read b) noexcept {
        const std::less<const float*> before;
        return !a.empty() && !b.empty() && before(a.data(),b.data()+b.size()) && before(b.data(),a.data()+a.size());
    }
    static bool safeOutput(StereoOut out,StereoIn in) noexcept {
        return out.left.size()==out.right.size() && out.left.size()<=maxOutput &&
            !overlap(out.left,out.right) && !overlap(out.left,in.left) && !overlap(out.left,in.right) &&
            !overlap(out.right,in.left) && !overlap(out.right,in.right);
    }
    static bool good(float x) noexcept {return std::isfinite(x) && std::abs(x)<=ceiling;}
    static void clear(StereoOut out) noexcept {
        std::ranges::fill(out.left,0.f);
        std::ranges::fill(out.right,0.f);
    }
    Packet silence(Id id,StereoOut out) const noexcept {
        clear(out);
        return {Status::rejected,state(id),0,0,0,true};
    }
    Packet reject(Id id,State why,StereoOut out,bool writable=true) noexcept {
        if(id && id<=(std::numeric_limits<Id>::max()>>bits)) {
            auto expect=pack(id,State::active);
            (void)gate_.compare_exchange_strong(expect,pack(id,why),std::memory_order_acq_rel);
        }
        if(writable) clear(out);
        return {Status::rejected,state(id),0,0,0,writable};
    }
    std::uint64_t targetCount(std::uint64_t in) const noexcept {
        // Ceiling: count the positions in [0, in). maxTimeline keeps the
        // numerator bounded without platform-specific 128-bit arithmetic.
        return (in*divisor_+increment_-1)/increment_;
    }
    void coefficients(unsigned input,unsigned output) noexcept {
        constexpr auto pi=std::numbers::pi_v<double>;
        const double fc=.45*std::min(1.0,static_cast<double>(output)/input);
        for(unsigned phase=0;phase<divisor_;++phase) {
            auto& row=poly_[phase];
            double sum=0.0;
            for(unsigned k=0;k<taps;++k) {
                const double offset=double(phase)/divisor_-(int(k)-(int(lookahead)-1));
                const double x=offset/lookahead;
                const double w=std::abs(x)>=1.0?0.0:.42+.5*std::cos(pi*x)+.08*std::cos(2*pi*x);
                const double h=offset==0.0?2.0*fc:std::sin(2*pi*fc*offset)/(pi*offset);
                row[k]=static_cast<float>(w*h);
                sum+=w*h;
            }
            for(auto& c:row) c=static_cast<float>(c/sum); // per-phase unity DC
        }
    }
    Frame get(int offset) const noexcept {
        if(offset<0 && center_<static_cast<unsigned>(-offset)) return {};
        const auto i=offset<0?center_-static_cast<unsigned>(-offset):center_+static_cast<unsigned>(offset);
        if(i>=inputCount_) return {}; // right padding on an explicitly ended interval
        return ring_[i&ringMask];
    }
    unsigned generate(unsigned count,StereoOut out) noexcept {
        clear(out);
        unsigned limited=0;
        for(unsigned i=0;i<count;++i) {
            double l=0.0,r=0.0;
            const auto& row=poly_[fraction_];
            for(unsigned k=0;k<taps;++k) {
                const auto s=get(int(k)-(int(lookahead)-1));
                const auto h=static_cast<double>(row[k]);
                l+=h*s.left; r+=h*s.right;
            }
            const auto peak=std::max(std::abs(l),std::abs(r));
            const auto gain=peak>ceiling?ceiling/peak:1.0;
            limited+=peak>ceiling;
            out.left[i]=static_cast<float>(std::clamp(l*gain,-double(ceiling),double(ceiling)));
            out.right[i]=static_cast<float>(std::clamp(r*gain,-double(ceiling),double(ceiling)));
            const auto next=fraction_+increment_;
            center_+=next/divisor_;
            fraction_=next%divisor_;
        }
        outputCount_+=count;
        return limited;
    }
    void seen() noexcept {
        observedIn_.store(inputCount_,std::memory_order_relaxed);
        observedOut_.store(outputCount_,std::memory_order_relaxed);
    }

    Plan plan_;
    Id bound_{},last_{};
    unsigned divisor_{},increment_{},fraction_{};
    std::uint64_t inputCount_{},outputCount_{},center_{};
    std::array<Frame,ringSize> ring_{};
    std::array<std::array<float,taps>,phases> poly_{};
    std::atomic<Id> gate_{0},observedIn_{0},observedOut_{0};
};

} // namespace voxgleam::routing::external_rate
