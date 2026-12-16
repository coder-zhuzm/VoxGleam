#pragma once
// Optional standalone adapter. No entry point, worker, client or broker.
#include "core/recommend/loopback_session.hpp"

#include <memory>
#include <optional>

namespace voxgleam::recommend::loopback {

[[nodiscard]] bool systemEphemeralKey(MutableKey key) noexcept;

class NativeTransport final : public LocalTransport {
public:
    NativeTransport(); // Does not initialize Winsock or open a socket.
    ~NativeTransport() override;
    NativeTransport(const NativeTransport&)=delete;
    NativeTransport& operator=(const NativeTransport&)=delete;

    // Both are one nonblocking step on the same owner executor. A scheduled
    // callback uses its original session/peer ticket, never the current one.
    [[nodiscard]] std::optional<PeerTicket> acceptOne(SessionOwner& owner,SessionTicket origin,
                                                     Time now) noexcept;
    [[nodiscard]] Intake readOne(SessionOwner& owner,PeerTicket peer,Time now) noexcept;

private:
    [[nodiscard]] std::optional<ListenerEvidence> bindDedicatedLoopback() noexcept override;
    void closeListener(SocketId listener) noexcept override;
    void closePeer(SocketId connection) noexcept override;
    [[nodiscard]] bool tryWrite(SocketId connection,std::string_view reply) noexcept override;

    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace voxgleam::recommend::loopback
