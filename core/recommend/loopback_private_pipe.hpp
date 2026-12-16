#pragma once
// Standalone, memory-only one-shot rendezvous. This code neither creates a
// pipe/process nor proves launch identity using descriptor metadata alone.
#include "core/recommend/loopback_session.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>

namespace voxgleam::recommend::loopback::rendezvous {

inline constexpr auto handoffWindow=std::chrono::seconds(20);
inline constexpr std::size_t packetBytes=24+keyBytes;
using Clock=Time(*)() noexcept;
using Bytes=std::span<const std::uint8_t>;

enum class Decision { absent, approvedOneFirstPartyLaunch };
struct LaunchIdentity {
    std::uint64_t generation{},clientInstance{},pipeInstance{};
    bool operator==(const LaunchIdentity&) const = default;
};
struct LaunchApproval {
    Decision decision{Decision::absent};
    LaunchIdentity identity;
    std::uint64_t expectedSessionGeneration{};
    Time confirmedAt{};
};

// These are assertions ONLY from a trusted launch supervisor using a retained
// process-instance binding and identical original pipe; never from a sent
// process ID, frame, environment, descriptor type check, or command line.
struct PipeWitness {
    LaunchIdentity identity;
    bool exactPrivateAnonymousPair{};
    bool inheritedByOnlyApprovedChild{};
    bool endsIsolatedAndNoninheritable{}; // Role/limits verified; all unintended copies closed.
    bool operator==(const PipeWitness&) const = default;
};

class LaunchSupervisor {
public:
    virtual ~LaunchSupervisor()=default;
    [[nodiscard]] virtual bool sameLiveApprovedInstance(LaunchIdentity identity) const noexcept=0;
};

class ParentWriter {
public:
    virtual ~ParentWriter()=default;
    [[nodiscard]] virtual PipeWitness witness() const noexcept=0;
    // Bounded single nonqueued write of these bytes. Never retain the span;
    // an interrupted, short, failed or ambiguous result is not retried.
    [[nodiscard]] virtual std::size_t tryWriteOnce(Bytes bytes) noexcept=0;
    // Invalidates the owned handle even if closure is unconfirmed.
    // Do not retry against the same raw number (it may be reused).
    [[nodiscard]] virtual bool closeOwnedOnce() noexcept=0;
};

class ChildReader {
public:
    virtual ~ChildReader()=default;
    [[nodiscard]] virtual PipeWitness witness() const noexcept=0;
    [[nodiscard]] virtual bool closeOwnedOnce() noexcept=0;
};

struct PreviewEndpoint {
    std::uint16_t ipv4LoopbackPort{}; // Address is always literal 127.0.0.1, never sent by the pipe.
    std::uint64_t sessionGeneration{};
};
class FirstPartyPreviewClient {
public:
    virtual ~FirstPartyPreviewClient()=default;
    // Only the approved process's preview caller may receive this borrowed
    // key. No general purpose export, logging, background dispatch or Apply.
    [[nodiscard]] virtual bool acceptPrivatePreview(PreviewEndpoint endpoint,KeyView key) noexcept=0;
    virtual void discardPrivatePreview() noexcept=0;
};

enum class State { idle, armed, delivered, revoked, poisoned };
enum class End { moreMayArrive, verifiedEof, failed };
enum class Intake { ignored, awaiting, admitted, rejected };

namespace detail {

inline constexpr std::array<std::uint8_t,6> tag{'V','G','L','B',1,1}; // v1, neutral-preview-only
inline constexpr std::size_t portAt=6, launchAt=8, sessionAt=16, keyAt=24;

inline bool eligible(const LaunchApproval& a) noexcept {
    return a.decision==Decision::approvedOneFirstPartyLaunch && a.identity.generation!=0 &&
           a.identity.clientInstance!=0 && a.identity.pipeInstance!=0 && a.expectedSessionGeneration!=0;
}
inline bool timely(const LaunchApproval& a,Time now) noexcept {
    return now>=a.confirmedAt && now-a.confirmedAt<handoffWindow;
}
inline bool matched(const LaunchApproval& a,const PipeWitness& w) noexcept {
    return w.identity==a.identity && w.exactPrivateAnonymousPair &&
           w.inheritedByOnlyApprovedChild && w.endsIsolatedAndNoninheritable;
}
inline void write64(std::span<std::uint8_t,8> to,std::uint64_t value) noexcept {
    for (std::size_t i=to.size();i!=0;--i) {
        to[i-1]=static_cast<std::uint8_t>(value&0xffU);
        value>>=8U;
    }
}
inline std::uint64_t read64(std::span<const std::uint8_t,8> from) noexcept {
    std::uint64_t value=0;
    for (const auto byte:from) value=(value<<8U)|byte;
    return value;
}
inline void encode(std::span<std::uint8_t,packetBytes> packet,const LaunchApproval& approval,
                   SessionTicket session,KeyView token) noexcept {
    std::copy(tag.begin(),tag.end(),packet.begin());
    packet[portAt]=static_cast<std::uint8_t>(session.port>>8U);
    packet[portAt+1]=static_cast<std::uint8_t>(session.port&0xffU);
    write64(packet.subspan<launchAt,8>(),approval.identity.generation);
    write64(packet.subspan<sessionAt,8>(),session.generation);
    std::copy(token.begin(),token.end(),packet.begin()+keyAt);
}
inline std::optional<PreviewEndpoint> decode(std::span<const std::uint8_t,packetBytes> packet,
                                             const LaunchApproval& approval) noexcept {
    const auto port=static_cast<std::uint16_t>((static_cast<unsigned>(packet[portAt])<<8U)|packet[portAt+1]);
    const auto session=read64(packet.subspan<sessionAt,8>());
    if (!std::equal(tag.begin(),tag.end(),packet.begin()) || !port ||
        read64(packet.subspan<launchAt,8>())!=approval.identity.generation ||
        session!=approval.expectedSessionGeneration ||
        !voxgleam::recommend::loopback::detail::sessionHasKey(packet.subspan<keyAt,keyBytes>())) return std::nullopt;
    return PreviewEndpoint{port,session};
}

} // namespace detail

// All collaborators are trusted local code, serialized, outlive the broker,
// and do not re-enter. A rejected arm does not adopt the passed handle.
class PrivatePipeBroker final : public LocalGrantBroker {
public:
    PrivatePipeBroker(LaunchApproval approval,LaunchSupervisor& supervisor,Clock clock) noexcept :
        approval_(approval),supervisor_(supervisor),clock_(clock) {}
    PrivatePipeBroker(const PrivatePipeBroker&)=delete;
    PrivatePipeBroker& operator=(const PrivatePipeBroker&)=delete;
    ~PrivatePipeBroker() override { cancel(); }

    [[nodiscard]] bool arm(ParentWriter& writer) noexcept {
        if (state_!=State::idle || !liveForHandoff() || !detail::matched(approval_,writer.witness())) return false;
        writer_=&writer;
        state_=State::armed;
        return true;
    }
    // The broker needs the exact SessionOwner instance as well as its ticket.
    // Do not call SessionOwner::start directly when using this rendezvous.
private:
    friend class DedicatedPreviewOwner;
    [[nodiscard]] std::optional<SessionTicket> startOwner(SessionOwner& owner) noexcept {
        if (boundOwner_ || !canHandoff()) { expireHandoff(); return std::nullopt; }
        boundOwner_=&owner;
        const auto session=owner.start(OptIn::confirmedForThisLocalClient,clock_());
        if (!session || !delivered_ || *session!=*delivered_) {
            if (session && owner.isCurrent(*session)) owner.stop();
            cancel();
            return std::nullopt;
        }
        return session;
    }
public:
    [[nodiscard]] bool readyForApprovedPeer() const noexcept override {
        return boundOwner_ && canHandoff();
    }
    [[nodiscard]] bool deliver(SessionTicket session,KeyView token) noexcept override {
        if (state_!=State::armed) return false;
        if (!readyForApprovedPeer() || session.generation!=approval_.expectedSessionGeneration ||
            !session.listener || !session.port || !voxgleam::recommend::loopback::detail::sessionHasKey(token)) {
            poison();
            return false;
        }
        std::array<std::uint8_t,packetBytes> packet{};
        detail::encode(packet,approval_,session,token);
        const auto count=writer_->tryWriteOnce(packet);
        lifetime_detail::wipe(packet.data(),packet.size());
        const bool confirmedClose=closeWriter();
        if (count!=packetBytes || !confirmedClose || !liveForHandoff()) {
            state_=State::poisoned;
            return false; // Wave3 must close the listener and discard its fresh key.
        }
        delivered_=session;
        state_=State::delivered;
        return true;
    }

    void revoke(SessionTicket session) noexcept override {
        if (state_==State::delivered && delivered_ && *delivered_==session) cancel();
    }
    void cancel() noexcept {
        const bool closed=closeWriter();
        delivered_.reset();
        if (!closed) state_=State::poisoned;
        else if (state_!=State::poisoned) state_=State::revoked;
    }
    void expireHandoff() noexcept {
        if (state_==State::armed && !canHandoff()) poison();
    }
    [[nodiscard]] State state() const noexcept { return state_; }

    // Require this guard before any native accept/read/flush and on the
    // authorized timer. Only stop this exact owner generation, never a newer
    // session due to a stale event. Once activated, Wave3's TTL applies.
private:
    [[nodiscard]] bool beforeOwnerIo(SessionOwner& owner,SessionTicket event) noexcept {
        if (boundOwner_!=&owner || !owner.isCurrent(event)) return false;
        if (state_!=State::delivered || !delivered_ || *delivered_!=event || !clock_ ||
            !supervisor_.sameLiveApprovedInstance(approval_.identity)) {
            owner.stop();
            cancel();
            return false;
        }
        owner.advance(clock_());
        return owner.isCurrent(event);
    }

    [[nodiscard]] bool canHandoff() const noexcept {
        return state_==State::armed && writer_ && liveForHandoff() &&
               detail::matched(approval_,writer_->witness());
    }
    [[nodiscard]] bool liveForHandoff() const noexcept {
        return clock_ && detail::eligible(approval_) && detail::timely(approval_,clock_()) &&
               supervisor_.sameLiveApprovedInstance(approval_.identity);
    }
    [[nodiscard]] bool closeWriter() noexcept {
        const auto writer=std::exchange(writer_,nullptr);
        return !writer || writer->closeOwnedOnce();
    }
    void poison() noexcept {
        (void)closeWriter();
        delivered_.reset();
        state_=State::poisoned;
    }

    const LaunchApproval approval_;
    LaunchSupervisor& supervisor_;
    Clock clock_{};
    ParentWriter* writer_{};
    const SessionOwner* boundOwner_{}; // Compared, not dereferenced; owner is managed by caller.
    std::optional<SessionTicket> delivered_;
    State state_{State::idle};
};

// One broker with a dedicated Wave3 owner wired to it at construction. An
// unrelated SessionOwner cannot be supplied as a launcher or approved target.
class DedicatedPreviewOwner final {
public:
    DedicatedPreviewOwner(LaunchApproval approval,LaunchSupervisor& supervisor,Clock clock,
                          LocalTransport& transport,Entropy entropy) noexcept :
        broker_(approval,supervisor,clock),owner_(transport,broker_,entropy) {}
    DedicatedPreviewOwner(const DedicatedPreviewOwner&)=delete;
    DedicatedPreviewOwner& operator=(const DedicatedPreviewOwner&)=delete;

    [[nodiscard]] bool arm(ParentWriter& writer) noexcept { return broker_.arm(writer); }
    [[nodiscard]] std::optional<SessionTicket> start() noexcept { return broker_.startOwner(owner_); }
    [[nodiscard]] State state() const noexcept { return broker_.state(); }
    void expireHandoff() noexcept { broker_.expireHandoff(); }
    void stop() noexcept { owner_.stop(); broker_.cancel(); }

    [[nodiscard]] bool beforeIo(SessionTicket event) noexcept {
        return broker_.beforeOwnerIo(owner_,event);
    }
    // Only serialize it into the trusted transport after beforeIo(event).
    // Constructing it or using it directly cannot prime an inactive broker.
    [[nodiscard]] SessionOwner& transportOwner() noexcept { return owner_; }

private:
    PrivatePipeBroker broker_;
    SessionOwner owner_; // Destroyed before the referenced broker.
};

// The trusted child's bootstrap supplies the same launch identity/expected
// generation independently of the packet. Feed only reads from that one pipe;
// verifiedEof and close success are adapter facts, never in-band bytes.
class PrivatePipeClient final {
public:
    PrivatePipeClient(LaunchApproval approval,FirstPartyPreviewClient& client,Clock clock) noexcept :
        approval_(approval),client_(client),clock_(clock) {}
    PrivatePipeClient(const PrivatePipeClient&)=delete;
    PrivatePipeClient& operator=(const PrivatePipeClient&)=delete;
    ~PrivatePipeClient() { cancel(); }

    [[nodiscard]] bool arm(ChildReader& reader) noexcept {
        if (state_!=State::idle || !live() || !detail::matched(approval_,reader.witness())) return false;
        reader_=&reader;
        state_=State::armed;
        return true;
    }
    [[nodiscard]] Intake feed(Bytes bytes,End end) noexcept {
        if (state_!=State::armed || !reader_) return Intake::ignored;
        if (!live() || !detail::matched(approval_,reader_->witness()) || end==End::failed ||
            bytes.size()>packet_.size()-received_) return reject();
        if (!bytes.empty()) {
            std::copy(bytes.begin(),bytes.end(),packet_.begin()+received_);
            received_+=bytes.size();
        }
        if (end==End::moreMayArrive) return Intake::awaiting;
        if (end!=End::verifiedEof || received_!=packet_.size()) return reject();

        const auto endpoint=detail::decode(packet_,approval_);
        if (!endpoint || !closeReader() || !live()) return reject();
        const bool used=client_.acceptPrivatePreview(*endpoint,KeyView(packet_.data()+detail::keyAt,keyBytes));
        clear();
        if (!used) client_.discardPrivatePreview();
        state_=used?State::delivered:State::poisoned;
        return used?Intake::admitted:Intake::rejected;
    }
    void expireHandoff() noexcept {
        if (state_==State::armed && !live()) (void)reject();
        if (state_==State::delivered) {
            const auto now=clock_(); // A delivered grant necessarily has an injected clock.
            if (now<approval_.confirmedAt || now-approval_.confirmedAt>=SessionOwner::sessionLimit) cancel();
        }
    }
    void cancel() noexcept {
        const bool closed=closeReader();
        if (state_==State::delivered) client_.discardPrivatePreview();
        clear();
        if (!closed) state_=State::poisoned;
        else if (state_!=State::poisoned) state_=State::revoked;
    }
    [[nodiscard]] State state() const noexcept { return state_; }

private:
    [[nodiscard]] bool live() const noexcept {
        return clock_ && detail::eligible(approval_) && detail::timely(approval_,clock_());
    }
    [[nodiscard]] bool closeReader() noexcept {
        const auto reader=std::exchange(reader_,nullptr);
        return !reader || reader->closeOwnedOnce();
    }
    void clear() noexcept {
        lifetime_detail::wipe(packet_.data(),packet_.size());
        received_=0;
    }
    [[nodiscard]] Intake reject() noexcept {
        (void)closeReader();
        clear();
        state_=State::poisoned;
        return Intake::rejected;
    }

    const LaunchApproval approval_;
    FirstPartyPreviewClient& client_;
    Clock clock_{};
    ChildReader* reader_{};
    std::array<std::uint8_t,packetBytes> packet_{};
    std::size_t received_{};
    State state_{State::idle};
};

} // namespace voxgleam::recommend::loopback::rendezvous
