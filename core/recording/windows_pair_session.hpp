#pragma once

// Development-only composition. This is NOT the microphone or destination
// authorization backend. No native transport is admitted by this version.
#include "core/recording/windows_input_transport.hpp"

namespace voxgleam::recording::windows_pair_session {
namespace in = windows_input_transport;
namespace wf = wasapi_raw;
using raw_input::Drain;
using in::Status;

struct Result {
    Status status;
    TakeReport pair{TakeStatus::cancelled,0,{}};
};

class Printer {
public:
    virtual ~Printer()=default;
    // Caller owns its frozen, zero-latency vocal-only graph. One physical
    // mono lane in, *full* stereo printed vocal out (never reverb alone).
    // Write every sample. No backing, monitor or stream mix.
    virtual bool render(wf::SelectedBlock, std::span<float>, std::span<float>) noexcept=0;
};

class Destination {
public:
    virtual ~Destination()=default;
    // Distinct from mic consent and the user's observation of a directory.
    virtual bool current() const noexcept=0;
    virtual std::shared_ptr<PrintedTakeSink> consume(unsigned sampleRate) noexcept=0;
};

// One persistent capture owner, on one worker thread. Its lifetime must
// cover the selected device, including quarantine. Only Control crosses
// threads. runFixture admits synthetic-only Ports; it has no product caller.
class Owner final {
public:
    explicit Owner(bool enabled=false) noexcept:enabled_(enabled) {}
    Owner(const Owner&)=delete;
    Owner& operator=(const Owner&)=delete;
    [[nodiscard]] bool quarantined() const noexcept {return held_!=nullptr;}
    // Never promotes an interrupted session to saved or reopens a port.
    bool retryDiscardAfterDrain() noexcept {
        if(!held_ || held_->closeAndDrain()!=Drain::closedAndDrained) return false;
        held_.reset();
        return true;
    }
    [[nodiscard]] Result runFixture(const in::Start& request,in::Control& controls,
                                    std::shared_ptr<in::Port> port,Destination& dest,Printer& print) {
        if(held_) return {Status::quarantined};
        if(!enabled_ || !port || !port->pathOnlyFixture()) return {Status::blocked};
        if(!request.explicitStart || !controls.claim()) return {Status::missingStart};
        const auto veto=[&]() noexcept -> std::optional<Status> {
            if(controls.revoked()) return Status::revoked;
            if(!in::detail::exact(request,port->identity())) return Status::stale;
            if(port->permission()!=wf::Access::allowed) return Status::permissionLost;
            if(!dest.current()) return Status::destinationUnverified;
            return {};
        };
        if(const auto s=veto()) return {*s};
        if(controls.stopping()) return {Status::revoked};
        const auto fmt=port->inspect();
        if(!in::detail::usable(request,fmt)) return {Status::badFormat};
        if(const auto s=veto()) return {*s};
        if(controls.stopping()) return {Status::revoked};
        auto sink=dest.consume(fmt.rate);
        if(!sink) return {Status::destinationUnverified};
        // Nonempty label needed by shared serializer. Never a filesystem
        // fallback: the nonnull paired sink owns all writes and publication.
        StemTake take("selected-pair",{fmt.rate,std::nullopt,{true,false,true,false}}, {}, sink);
        if(take.status()!=TakeStatus::capturing) return {Status::writerFailure};
        std::optional<std::uint64_t> end;
        const auto finish=[&](Status status,bool sealed) -> Result {
            if(port->closeAndDrain()!=Drain::closedAndDrained) {
                // All data here were copied on this pull worker. Never hold
                // writable files in quarantine: abandon them; retain the
                // exact native owner for manual close/discard retry only.
                held_=port;
                return {Status::quarantined,take.cancel()};
            }
            if(!sealed) return {status,take.cancel()};
            if(const auto s=veto()) return {*s,take.cancel()};
            if(!end) return {Status::empty,take.cancel()};
            const auto report=take.finish(*end);
            return {report.status==TakeStatus::published?Status::saved:Status::writerFailure,report};
        };
        if(const auto s=veto()) return {*s,take.cancel()};
        if(controls.stopping()) return {Status::revoked,take.cancel()};
        if(const auto t=port->prepare();t!=in::Traffic::ready) return finish(in::detail::error(t),false);
        if(const auto s=veto()) return finish(*s,false);
        if(controls.stopping()) return finish(Status::revoked,false);
        if(const auto t=port->start();t!=in::Traffic::ready) return finish(in::detail::error(t),false);
        unsigned idle=0;
        for(;;) {
            if(const auto s=veto()) return finish(*s,false);
            const auto wait=port->wait();
            if(wait!=in::Traffic::ready && wait!=in::Traffic::idle) return finish(in::detail::error(wait),false);
            bool consumed=false;
            while(wait==in::Traffic::ready) {
                if(const auto s=veto()) return finish(*s,false);
                wf::PacketView packet{};
                const auto t=port->packet(packet);
                if(t==in::Traffic::idle) break;
                if(t!=in::Traffic::packet) return finish(in::detail::error(t),false);
                consumed=true;
                in::detail::PacketPin pin(*port);
                auto failure=veto();
                // Copy from a single borrowed packet and its native 64-bit
                // position. No processing or file I/O under GetBuffer.
                std::optional<wf::SelectedBlock> source;
                if(!failure) {
                    source=scratch_.project(request.choice,fmt,packet).selected;
                    if(!source || (end && *end!=source->firstFrame)) failure=Status::packetFault;
                }
                if(!pin.finish()) return finish(Status::driverFailure,false);
                if(failure) return finish(*failure,false);
                if(const auto s=veto()) return finish(*s,false);
                // The first real, continuous packet seen after explicit Stop
                // is the exclusive end marker. Never process its contents.
                if(controls.stopping()) return finish(Status::saved,true);
                const auto n=source->mono.size();
                auto l=std::span(left_).first(n), r=std::span(right_).first(n);
                // Reject partial processor writes rather than reusing the
                // preceding block's stereo samples.
                std::fill(l.begin(),l.end(),std::numeric_limits<float>::quiet_NaN());
                std::fill(r.begin(),r.end(),std::numeric_limits<float>::quiet_NaN());
                if(!print.render(*source,l,r)) return finish(Status::packetFault,false);
                if(const auto s=veto()) return finish(*s,false);
                if(!take.push({source->firstFrame,n,source->mono,{},{l,r},{}}) ||
                   take.drain()!=TakeStatus::capturing) return finish(Status::writerFailure,false);
                end=source->firstFrame+n;
            }
            if(consumed) idle=0;
            else if(++idle>=100) return finish(Status::noBoundary,false);
        }
    }
private:
    const bool enabled_;
    std::shared_ptr<in::Port> held_;
    wf::PacketScratch scratch_;
    std::array<float,StemTake::maxFrames> left_{},right_{};
};
}
