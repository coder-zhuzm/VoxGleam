#pragma once

#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>

// Standalone native-rate INPUT verification candidate. Neither transport
// authority nor WAV writer; not built into either desktop target.
namespace voxgleam::recording::mac_native_rate_input {
using Epoch=std::uint64_t;
using Object=std::uint32_t;
inline constexpr unsigned maxChannels=32, maxFrames=8192;
[[nodiscard]] constexpr bool nativeRate(unsigned hz) noexcept {
    return hz==8000 || hz==16000 || hz==24000 || hz==32000;
}
enum class Transport { unsupported, builtIn, usb, bluetooth, bluetoothLE };
struct Format {
    double rate{};
    std::uint32_t id{},flags{},bytesPacket{},framesPacket{},bytesFrame{},channels{},bits{};
    bool pcm{}, planar{}, nativeFloat32{};
    friend bool operator==(const Format&,const Format&)=default;
};
struct Route {
    Object device{},stream{};
    Transport transport{Transport::unsupported};
    std::optional<Object> inputDataSource; // missing property differs from value 0
    std::optional<Object> clockDomain;
    unsigned firstChannel{},period{};
    double nominalRate{};
    Format physical,virtualFormat;
    friend bool operator==(const Route&,const Route&)=default;
};
struct Selection {
    std::string uid;
    Epoch catalog{},incarnation{};
    unsigned expectedRate{}, selectedChannel{}; // zero-based in the selected stream
    Route offered; // exact pinned route reported at selection, not a friendly label/default
};
struct UnitReadback {
    Object device{};
    bool appleAUHAL{},inputEnabled{},outputDisabled{};
    Format hardwareSide,clientSide;
    std::array<std::int32_t,maxChannels> channelMap{};
    unsigned mapEntries{};
    friend bool operator==(const UnitReadback&,const UnitReadback&)=default;
};
struct Reading {
    Route route;
    UnitReadback unit;
    double measuredRate{}; // HAL timestamp-derived actual rate, NOT a nominal fallback
};
struct TickScale {
    std::uint32_t numer{},denom{}; // host tick -> nanoseconds
};
struct Stamp {
    std::uint64_t hostTicks{};
    double sampleTime{};
    unsigned frames{};
    bool sampleTimeValid{},hostTimeValid{},discontinuity{};
};

enum class Fault : std::uint8_t {
    none, invalidSelection, unreadable, routeChanged, wrongAU, mapping,
    measuredRate, notification, badTimestamp, discontinuity, frameGap, clockRate, overlap
};
enum class Phase { ignored, observing, window, rejected };
struct Checkpoint {
    Phase phase{Phase::ignored};
    std::uint64_t verifiedThrough{}; // exclusive first-frame coordinate; never includes the newest packet
};

[[nodiscard]] inline bool sameClock(double measured,double declared) noexcept {
    // Real oscillator/timestamp measurements need not be exact integer
    // rates. 1000 ppm is a conservative prototype tolerance, not a claim
    // about every driver. Negotiated nominal/ASBD rates still match exactly.
    return std::isfinite(measured) && std::isfinite(declared) && declared>0 &&
           std::abs(measured-declared)<=declared*0.001;
}
[[nodiscard]] inline bool usablePcm(const Format& f,unsigned rate,unsigned channels) noexcept {
    const unsigned lanes=f.planar?1:channels;
    return f.pcm && f.rate==double(rate) && f.channels==channels && channels &&
           f.framesPacket==1 && f.bytesPacket==f.bytesFrame && f.bytesFrame &&
           f.bytesFrame<=lanes*8 && f.bytesFrame%lanes==0 &&
           f.bits && f.bits<=f.bytesFrame/lanes*8;
}
[[nodiscard]] inline Fault assess(const Selection& p,const Reading& q) noexcept {
    const auto& r=p.offered;
    const auto n=r.virtualFormat.channels;
    if(p.uid.empty() || p.uid.size()>4096 || p.uid.find('\0')!=std::string::npos ||
       !p.catalog || !p.incarnation || !r.device || !r.stream ||
       r.transport==Transport::unsupported || r.firstChannel!=1 || !r.period ||
       r.period>maxFrames || !n || n>maxChannels || p.selectedChannel>=n ||
       !nativeRate(p.expectedRate) || r.nominalRate!=double(p.expectedRate) ||
       !usablePcm(r.physical,p.expectedRate,n) || !usablePcm(r.virtualFormat,p.expectedRate,n))
        return Fault::invalidSelection;
    if(r!=q.route) return Fault::routeChanged;
    const auto& u=q.unit;
    if(!u.appleAUHAL || !u.inputEnabled || !u.outputDisabled || u.device!=r.device ||
       u.hardwareSide!=r.virtualFormat || !usablePcm(u.clientSide,p.expectedRate,n) ||
       !u.clientSide.nativeFloat32 || !u.clientSide.planar ||
       u.clientSide.bytesFrame!=4 || u.clientSide.bits!=32) return Fault::wrongAU;
    // No silent remapping/downmix. All original channels must come through
    // unchanged by position; a future writer extracts only selectedChannel.
    if(u.mapEntries!=n) return Fault::mapping;
    for(unsigned i=0;i<n;++i)
        if(u.channelMap[i]!=static_cast<std::int32_t>(i)) return Fault::mapping;
    if(!sameClock(q.measuredRate,double(p.expectedRate))) return Fault::measuredRate;
    return Fault::none;
}

// One non-renewable epoch. Owner may poll read-only snapshots; operation
// events must separately invoke changed() even when facts change and return.
// accept() does no I/O, allocation or locks. Overlapping callbacks revoke
// instead of serializing on the RT thread. All checkpoints are provisional:
// only a separate owner can stop, positively drain callbacks and events,
// perform a final exact recheck, then decide whether to publish any samples.
class Monitor final {
public:
    Monitor(Epoch epoch, Selection selected, const std::optional<Reading>& initial,TickScale ticks) noexcept
        : epoch_(epoch),selected_(std::move(selected)),ticks_(ticks) {
        if(!epoch_ || !ticks_.denom || !ticks_.numer) fail(Fault::invalidSelection);
        recheck(epoch_,initial);
    }
    [[nodiscard]] Fault fault() const noexcept { return fault_.load(std::memory_order_acquire); }
    void changed(Epoch epoch) noexcept {
        if(epoch && epoch==epoch_) fail(Fault::notification);
    }
    void recheck(Epoch epoch,const std::optional<Reading>& fresh) noexcept {
        if(!epoch || epoch!=epoch_ || fault()!=Fault::none) return;
        if(!fresh) {fail(Fault::unreadable); return;}
        const auto problem=assess(selected_,*fresh);
        if(problem!=Fault::none) {fail(problem); return;}
        // Validate before quantizing. Supported rates and tolerance bound
        // the positive milliHz reading to well below UINT32_MAX.
        actualMilliHz_.store(static_cast<std::uint32_t>(std::lround(fresh->measuredRate*1000)),
                            std::memory_order_release);
    }
    [[nodiscard]] Checkpoint accept(Epoch epoch,Stamp stamp) noexcept {
        if(!epoch || epoch!=epoch_) return {};
        if(fault()!=Fault::none) return {Phase::rejected};
        if(feeding_.test_and_set(std::memory_order_acq_rel)) {
            fail(Fault::overlap); return {Phase::rejected};
        }
        struct Exit {std::atomic_flag& flag; ~Exit(){flag.clear(std::memory_order_release);}} exit{feeding_};
        const auto reject=[this](Fault reason) noexcept {
            fail(reason); return Checkpoint{Phase::rejected};
        };
        if(stamp.discontinuity) return reject(Fault::discontinuity);
        constexpr double exactLimit=9007199254740992.;
        if(!stamp.sampleTimeValid || !stamp.hostTimeValid || !stamp.frames ||
           stamp.frames>maxFrames || !stamp.hostTicks || !std::isfinite(stamp.sampleTime) ||
           stamp.sampleTime<0 || stamp.sampleTime>=exactLimit-stamp.frames ||
           std::trunc(stamp.sampleTime)!=stamp.sampleTime) return reject(Fault::badTimestamp);
        const auto first=static_cast<std::uint64_t>(stamp.sampleTime);
        if(seen_) {
            if(first!=next_) return reject(Fault::frameGap);
            if(stamp.hostTicks<=previousHost_) return reject(Fault::badTimestamp);
        } else {
            seen_=true;
            anchorFrame_=first; anchorHost_=stamp.hostTicks;
        }
        previousHost_=stamp.hostTicks;
        next_=first+stamp.frames;
        const auto n=first-anchorFrame_;
        const auto hz=selected_.expectedRate;
        const double secs=(static_cast<double>(stamp.hostTicks-anchorHost_)*ticks_.numer/ticks_.denom)*1.e-9;
        if(n<hz/4) { // at least 250 ms for first and all subsequent windows
            if(secs>0.5) return reject(Fault::clockRate); // insufficient samples, stalled clock
            return {fault()==Fault::none?Phase::observing:Phase::rejected};
        }
        const double hzFromStamps=static_cast<double>(n)/secs;
        const double hzFromHal=actualMilliHz_.load(std::memory_order_acquire)/1000.;
        if(!sameClock(hzFromStamps,double(hz)) || !sameClock(hzFromStamps,hzFromHal))
            return reject(Fault::clockRate);
        anchorFrame_=first; anchorHost_=stamp.hostTicks;
        if(fault()!=Fault::none) return {Phase::rejected};
        return {Phase::window,first};
    }

private:
    void fail(Fault why) noexcept {
        auto prior=Fault::none;
        (void)fault_.compare_exchange_strong(prior,why,std::memory_order_acq_rel);
    }
    static_assert(std::atomic<std::uint32_t>::is_always_lock_free);
    static_assert(std::atomic<Fault>::is_always_lock_free);
    const Epoch epoch_;
    const Selection selected_;
    const TickScale ticks_;
    std::atomic<Fault> fault_{Fault::none};
    std::atomic<std::uint32_t> actualMilliHz_{};
    std::atomic_flag feeding_{};
    // Only the current callback (feeding_) may touch these fields.
    bool seen_{};
    std::uint64_t previousHost_{},next_{},anchorFrame_{},anchorHost_{};
};
} // namespace voxgleam::recording::mac_native_rate_input
