#pragma once
#include "core/recording/wasapi_mic_activation.hpp"
#include "core/recording/wasapi_raw_input.hpp"
#include <array>

namespace voxgleam::recording::windows_input_transport {
namespace act=mic_activation;
namespace raw=raw_input;
namespace wf=wasapi_raw;
using Id=raw::Id;

// Trusted capture-activation owner constructs this from the same scoped
// Target used by the completed OS request, its *actual* returned client,
// the picker/stream generation, and independently verified permissions.
// Not derivable from an arbitrary IAudioClient, prior text receipt, endpoint
// name or MMDevice ID. The candidate has no automatic/production caller.
struct AuthorizedIdentity {
    std::wstring_view exactInterface; // owner-thread, never log or persist
    Id authorization{},catalog{},incarnation{};
    bool captureOnly{}, fromExactActivation{};
};
struct Start {
    const act::Target& input;
    raw::Choice choice; // one logical input registered to this exact interface/epoch
    std::filesystem::path destination;
    Id authorization{};
    bool explicitStart{};
};
class Control final {
public:
    // One fresh control per declared Start. No automatic repeat/reconnect.
    [[nodiscard]] bool claim() noexcept {return !claimed_.exchange(true);}
    void stop() noexcept {stop_.store(true);}
    void revoke() noexcept {revoked_.store(true);}
    [[nodiscard]] bool stopping() const noexcept {return stop_.load();}
    [[nodiscard]] bool revoked() const noexcept {return revoked_.load();}
private:
    std::atomic_bool claimed_{false},stop_{false},revoked_{false};
};
enum class Traffic { ready, idle, packet, deviceLost, denied, faulty };
enum class Status { blocked, missingStart, stale, denied, badFormat, driverFailure, noBoundary,
                    packetFault, permissionLost, revoked, saved, empty, quarantined, writerFailure,
                    destinationUnverified };
struct Outcome {
    Status status{Status::blocked};
    std::optional<raw::Finished> file;
    Id retainedLease{}; // nonzero only when physical shutdown could not be proved
};

// All methods execute on ONE COM owner thread, no user data or output route.
// If packet() returns Traffic::packet, its reference is valid ONLY until
// release(); releases are balanced even on cancel, malformed samples and Stop.
class Port {
public:
    virtual ~Port()=default;
    // Selection paths are not durable publication authority. Immutable on
    // the native port; the exact broker wrapper preserves the source value.
    [[nodiscard]] bool pathOnlyFixture() const noexcept {return fixture_;}
    [[nodiscard]] virtual AuthorizedIdentity identity() const noexcept=0;
    [[nodiscard]] virtual wf::Access permission() const noexcept=0;
    [[nodiscard]] virtual wf::NativeFormat inspect() noexcept=0;
    [[nodiscard]] virtual Traffic prepare() noexcept=0;
    [[nodiscard]] virtual Traffic start() noexcept=0;
    [[nodiscard]] virtual Traffic wait() noexcept=0; // <= 20 ms per native idle wait
    [[nodiscard]] virtual Traffic packet(wf::PacketView&) noexcept=0;
    [[nodiscard]] virtual bool release() noexcept=0;
    [[nodiscard]] virtual raw::Drain closeAndDrain() noexcept=0; // exactly-owned services and event retired
protected:
    Port()=default; // native: a verified handle-bound publisher is required
    enum class Synthetic { pathOnlyFixture };
    explicit Port(Synthetic) noexcept : fixture_(true) {}
    Port(const Port& wrapped) noexcept : fixture_(wrapped.fixture_) {}
    Port& operator=(const Port&)=delete;
private:
    const bool fixture_{false};
};

namespace detail {
[[nodiscard]] inline bool exact(const Start& req,const AuthorizedIdentity& d) noexcept {
    const auto path=req.input.pathForActivation();
    return !path.empty() && path==d.exactInterface && req.authorization && req.authorization==d.authorization &&
        req.choice.catalog && req.choice.catalog==d.catalog && req.choice.incarnation &&
        req.choice.incarnation==d.incarnation && req.choice.input && d.captureOnly && d.fromExactActivation;
}
[[nodiscard]] inline bool usable(const Start& req,const wf::NativeFormat& f) noexcept {
    return f.sharedFloat32 && f.channels==req.choice.channels && f.rate==req.choice.rate &&
        (f.rate==44100 || f.rate==48000) && f.channels && f.channels<=32 &&
        req.choice.monoChannel<f.channels && f.bytesPerFrame==sizeof(float)*f.channels;
}
[[nodiscard]] inline bool freshDestination(const std::filesystem::path& path) noexcept {
    try {
        namespace fs=std::filesystem;
        if (!path.is_absolute() || path.filename().empty() || path.filename()=="." || path.filename()=="..")
            return false;
        std::error_code e;
        const auto parent=path.parent_path();
        if (fs::canonical(parent,e)!=parent || e || !fs::is_directory(parent,e) || e) return false;
        const auto prior=fs::symlink_status(path,e); // refuse even dangling aliases
        return prior.type()==fs::file_type::not_found && (e==std::errc::no_such_file_or_directory || !e);
    } catch (...) {return false;}
}
[[nodiscard]] inline Status error(Traffic t) noexcept {
    return t==Traffic::deviceLost?Status::stale:t==Traffic::denied?Status::permissionLost:Status::driverFailure;
}
class PacketPin final {
public:
    explicit PacketPin(Port& port) noexcept:port_(port) {}
    ~PacketPin(){if (!ended_) (void)port_.release();}
    PacketPin(const PacketPin&)=delete;
    PacketPin& operator=(const PacketPin&)=delete;
    [[nodiscard]] bool finish() noexcept {ended_=true; return port_.release();}
private:
    Port& port_;
    bool ended_{};
};
}
class Transport final {
public:
    explicit Transport(bool enabledCandidate=false) noexcept:enabled_(enabledCandidate) {}
    Transport(const Transport&)=delete;
    Transport& operator=(const Transport&)=delete;

    // Synchronous on a dedicated owner. UI stop/revoke uses only Control.
    // Transport and port must outlive quarantine, including shutdown proof.
    [[nodiscard]] Outcome run(const Start& req,Control& controls,Port& driver,raw::Take& writer) noexcept {
        if (!enabled_ || quarantined_) return {quarantined_?Status::quarantined:Status::blocked,{},quarantined_};
        if (!req.explicitStart || !controls.claim()) return {Status::missingStart,{},0};
        if (controls.revoked() || controls.stopping()) return {Status::revoked,{},0};
        if (!detail::exact(req,driver.identity())) return {Status::stale,{},0};
        if (driver.permission()!=wf::Access::allowed) return {Status::denied,{},0};
        // The available writer is pathname-based. Native capture must remain
        // stopped until the chooser's exact directory can anchor create,
        // WAV writes, cancellation and final no-replace publish. Never
        // substitute canonical()/freshDestination() for that authority.
        if (!driver.pathOnlyFixture()) return {Status::destinationUnverified,{},0};
        if (!detail::freshDestination(req.destination)) return {Status::writerFailure,{},0};

        const auto before=driver.inspect(); // on already-owned, authorized client
        if (!detail::usable(req,before)) return {Status::badFormat,{},0};
        const auto veto=[&]() -> std::optional<Status> {
            if (controls.revoked()) return Status::revoked;
            if (!detail::exact(req,driver.identity())) return Status::stale;
            if (driver.permission()!=wf::Access::allowed) return Status::permissionLost;
            return {};
        };
        if (const auto reason=veto()) return {*reason,{},0};
        const auto observation=[&] {
            return raw::Observation{req.choice,detail::exact(req,driver.identity()),
                                    driver.permission()==wf::Access::allowed,detail::usable(req,before)};
        };
        const auto lease=writer.reserve(req.choice,observation(),true);
        if (!lease) return {Status::writerFailure,{},0};

        const auto finish=[&](Status cause,bool keep) noexcept -> Outcome {
            if (!keep) writer.revoke(lease);
            if (driver.closeAndDrain()!=raw::Drain::closedAndDrained) {
                writer.revoke(lease);
                quarantined_=lease;
                // Keep exact port and writer in quarantine; don't report even
                // a sealed take as saved if driver shutdown wasn't proved.
                return {Status::quarantined,{},lease};
            }
            if (keep) {
                if (const auto reason=veto()) {writer.revoke(lease); cause=*reason; keep=false;}
            }
            const auto closed=writer.close(lease,raw::Drain::closedAndDrained);
            if (!closed) return {Status::writerFailure,{},0};
            if (!keep) return {cause,{},0};
            if (closed->writer.status==TakeStatus::published) return {Status::saved,closed,0};
            if (closed->writer.status==TakeStatus::noFrames) return {Status::empty,{},0};
            return {Status::writerFailure,{},0};
        };
        if (controls.stopping()) return finish(Status::revoked,false);
        if (const auto prepared=driver.prepare();prepared!=Traffic::ready) return finish(detail::error(prepared),false);
        if (const auto reason=veto()) return finish(*reason,false);
        if (!writer.prepared(lease,observation()) || !writer.start(lease,req.destination,observation()))
            return finish(Status::writerFailure,false);
        if (const auto reason=veto()) return finish(*reason,false);
        if (controls.stopping()) return finish(Status::revoked,false);
        if (const auto started=driver.start();started!=Traffic::ready) return finish(detail::error(started),false);

        unsigned idle=0;
        bool closing=false;
        for (;;) {
            if (const auto reason=veto()) return finish(*reason,false);
            if (controls.stopping() && !closing) {
                closing=writer.stop(lease); // next real valid packet confirms boundary
                if (!closing) return finish(Status::writerFailure,false);
                idle=0;
            }
            const auto w=driver.wait();
            if (w!=Traffic::ready && w!=Traffic::idle) return finish(detail::error(w),false);
            if (w==Traffic::idle) {
                if (++idle>=100) return finish(Status::noBoundary,false);
                continue;
            }
            // Drain available packets for this input event, in exact order.
            // Back-to-back packets cannot starve cancel/permission checks.
            bool consumed=false;
            for (;;) {
                if (const auto reason=veto()) return finish(*reason,false);
                if (controls.stopping() && !closing) {
                    closing=writer.stop(lease);
                    if (!closing) return finish(Status::writerFailure,false);
                    idle=0;
                }
                wf::PacketView packet;
                const auto which=driver.packet(packet);
                if (which==Traffic::idle) break;
                if (which!=Traffic::packet) return finish(detail::error(which),false);
                consumed=true;
                detail::PacketPin pinned(driver);
                auto reject=veto();
                if (!reject && controls.stopping() && !closing) {
                    closing=writer.stop(lease);
                    if (!closing) reject=Status::writerFailure;
                }
                auto fed=raw::Feed::ignored;
                if (!reject) fed=feed(writer,lease,req.choice,before,packet);
                if (!pinned.finish()) return finish(Status::driverFailure,false);
                if (reject) return finish(*reject,false);
                if (fed==raw::Feed::stopBoundary) return finish(Status::saved,true);
                if (fed==raw::Feed::rejected) return finish(Status::packetFault,false);
                if (fed!=raw::Feed::queued) return finish(Status::writerFailure,false);
                writer.service(lease); // after native buffer was returned
                if (writer.phase(lease)==raw::Phase::writeFailed) return finish(Status::writerFailure,false);
            }
            if (consumed) idle=0;
            else if (++idle>=100) return finish(Status::noBoundary,false);
        }
    }

private:
    [[nodiscard]] raw::Feed feed(raw::Take& take,Id id,const raw::Choice& selected,
                                 const wf::NativeFormat& format,const wf::PacketView& packet) noexcept {
        static_assert(std::numeric_limits<float>::is_iec559 && std::endian::native==std::endian::little);
        const auto n=packet.frames;
        const bool shape=n && n<=StemTake::maxFrames &&
            (packet.silent || packet.interleaved.size()==std::size_t(n)*format.bytesPerFrame);
        std::array<Samples,32> lanes{};
        if (shape && packet.positionKnown && !packet.discontinuity) {
            for (unsigned c=0;c<format.channels;++c) {
                auto& samples=scratch_[c];
                if (packet.silent) std::fill_n(samples.begin(),n,0.f);
                else for (std::size_t i=0;i<n;++i)
                    std::memcpy(&samples[i],packet.interleaved.data()+
                                (i*format.channels+c)*sizeof(float),sizeof(float));
                lanes[c]={samples.data(),n};
            }
        }
        return take.feed(id,{selected.input,selected.incarnation,packet.position,
            {lanes.data(),shape?format.channels:0},packet.positionKnown,packet.discontinuity});
    }
    const bool enabled_;
    Id quarantined_{};
    std::array<std::array<float,StemTake::maxFrames>,32> scratch_{}; // allocate on owning worker before preparing
};
}
