// Inert lifecycle fixtures: no NativeTransport, sockets, files or real bearer.
#include "core/recommend/loopback_session.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>

namespace {
namespace lb=voxgleam::recommend::loopback;
using namespace std::chrono_literals;

constexpr std::uint16_t boundPort=48138;
constexpr lb::Endpoint localhost{lb::Family::ipv4,{127,0,0,1},boundPort};
constexpr lb::AcceptedSocket inbound{localhost,{lb::Family::ipv4,{127,0,0,1},49031}};
constexpr std::string_view mockToken=
    "6a6a6a6a6a6a6a6a6a6a6a6a6a6a6a6a"
    "6a6a6a6a6a6a6a6a6a6a6a6a6a6a6a6a";
static_assert(mockToken.size()==lb::keyBytes*2);
constexpr lb::Time now{};

int failures=0,entropyCalls=0;
enum class EntropyMode { good, fail, zero };
EntropyMode entropyMode=EntropyMode::good;

void check(bool condition,std::string_view name) {
    if (condition) return;
    ++failures;
    std::cerr<<name<<'\n'; // Only labels, never wires, secrets or inputs.
}

bool syntheticEntropy(lb::MutableKey out) noexcept {
    ++entropyCalls;
    std::fill(out.begin(),out.end(),entropyMode==EntropyMode::zero?0:0x6a);
    return entropyMode!=EntropyMode::fail;
}

class Transport final : public lb::LocalTransport {
public:
    int binds{},listenersClosed{},peersClosed{},writes{};
    lb::SocketId next{100},lastClose{},lastWrite{};
    lb::Endpoint bound=localhost;
    bool emitComplete=true;
    std::array<char,4608> lastResponse{};
    std::size_t size{};

    std::optional<lb::ListenerEvidence> bindDedicatedLoopback() noexcept override {
        ++binds;
        return lb::ListenerEvidence{next++,bound};
    }
    void closeListener(lb::SocketId) noexcept override { ++listenersClosed; }
    void closePeer(lb::SocketId id) noexcept override { ++peersClosed; lastClose=id; }
    bool tryWrite(lb::SocketId id,std::string_view bytes) noexcept override {
        ++writes;
        lastWrite=id;
        size=std::min(bytes.size(),lastResponse.size());
        std::copy_n(bytes.begin(),size,lastResponse.begin());
        return emitComplete;
    }
    [[nodiscard]] std::string_view wire() const noexcept { return {lastResponse.data(),size}; }
};

class Broker final : public lb::LocalGrantBroker {
public:
    int grants{},revokes{};
    bool primed{},delivered=true,onlyDummy{};
    lb::SessionTicket revoked{};
    bool readyForApprovedPeer() const noexcept override { return primed; }
    bool deliver(lb::SessionTicket,lb::KeyView key) noexcept override {
        ++grants;
        onlyDummy=std::all_of(key.begin(),key.end(),[](auto b){return b==0x6a;});
        return delivered;
    }
    void revoke(lb::SessionTicket session) noexcept override {
        ++revokes;
        revoked=session;
    }
};

std::string request(std::string_view extra={}) {
    constexpr std::string_view body=R"({"schemaVersion":1,"params":{"hpfHz":75}})";
    std::string wire(lb::requestLine);
    wire.append("\r\nHost: 127.0.0.1:48138\r\nAuthorization: Bearer ").append(mockToken)
        .append("\r\nContent-Type: application/json\r\nContent-Length: ")
        .append(std::to_string(body.size())).append("\r\n").append(extra).append("\r\n").append(body);
    return wire;
}

lb::PeerEvidence proof(lb::SessionTicket s,lb::SocketId c) {
    return {c,s.listener,inbound};
}

} // namespace

int main() {
    Transport io;
    Broker broker;
    lb::SessionOwner owner(io,broker,syntheticEntropy);
    constexpr auto approved=lb::OptIn::confirmedForThisLocalClient;
    check(!owner.start(lb::OptIn::absent,now) && io.binds==0 && entropyCalls==0,"off by default");
    check(!owner.start(approved,now) && io.binds==0 && entropyCalls==0,"no unsafe broker fallback");
    broker.primed=true;
    io.bound={lb::Family::ipv4,{0,0,0,0},boundPort};
    check(!owner.start(approved,now) && io.listenersClosed==1 && entropyCalls==0,
          "invalid bind evidence closes before key generation");
    io.bound=localhost;

    entropyMode=EntropyMode::fail;
    check(!owner.start(approved,now) && io.listenersClosed==2 && entropyCalls==1 && broker.grants==0,
          "partial entropy failure");
    entropyMode=EntropyMode::zero;
    check(!owner.start(approved,now) && io.listenersClosed==3 && entropyCalls==2 && broker.grants==0,
          "zero key never handed off");
    entropyMode=EntropyMode::good;
    broker.delivered=false;
    check(!owner.start(approved,now) && io.listenersClosed==4 && broker.grants==1 && broker.revokes==1,
          "unacknowledged handoff is revoked and listener closes");

    broker.delivered=true;
    const auto session=owner.start(approved,now);
    check(session && session->port==boundPort && owner.isCurrent(*session) && broker.onlyDummy,
          "active only with exact actual port and approved handoff");
    if (!session) return 1;
    check(!owner.start(approved,now),"no implicit restart");
    auto foreign=proof(*session,9000);
    foreign.socket.peer.address={127,0,0,2};
    check(!owner.accept(*session,foreign,now) && io.lastClose==9000,"exact OS peer enforced");
    foreign=proof(*session,9001);
    ++foreign.listener;
    check(!owner.accept(*session,foreign,now) && io.lastClose==9001,"exact listener identity enforced");
    const auto first=owner.accept(*session,proof(*session,9002),now);
    if (!first) return 1;
    const auto beforeDuplicate=io.peersClosed;
    check(!owner.accept(*session,proof(*session,9002),now) && io.peersClosed==beforeDuplicate,
          "duplicate completion cannot close the active handle");
    check(!owner.accept(*session,proof(*session,9003),now) && io.lastClose==9003,
          "only one accepted peer at a time");

    const auto wire=request();
    const auto cut=wire.find("\r\n\r\n")+4;
    const auto header=owner.receive(*first,std::string_view(wire).substr(0,cut),lb::ReadState::moreMayArrive,now);
    check(header.progress==lb::Progress::waiting && header.moreBodyBytes==wire.size()-cut && io.writes==0,
          "sole parser asks for the exact missing body");
    auto pending=owner.receive(*first,std::string_view(wire).substr(cut),lb::ReadState::moreMayArrive,now+10ms);
    check(pending.progress==lb::Progress::ready && io.writes==0,"prepare without writing");
    owner.stop();
    check(!owner.isCurrent(*first) && !owner.flush(*first,now+11ms) && io.writes==0 &&
          io.lastClose==first->connection && broker.revoked==*session,"revoke discards pending reply");

    const int priorEntropy=entropyCalls;
    const auto restarted=owner.start(approved,now+20ms);
    if (!restarted) return 1;
    check(restarted->generation!=session->generation && restarted->port==session->port &&
          entropyCalls==priorEntropy+1,"same port gets a new generation and new entropy request");
    const auto second=owner.accept(*restarted,proof(*restarted,9004),now+20ms);
    if (!second) return 1;
    const auto count=io.peersClosed;
    (void)owner.receive(*first,wire,lb::ReadState::finalBytes,now); // Stale event with an old clock.
    owner.abandon(*first);
    check(!owner.flush(*first,now) && io.peersClosed==count && owner.isCurrent(*second),
          "stale callbacks cannot advance or touch the new peer");
    check(owner.receive(*second,request("Origin: null\r\n"),lb::ReadState::finalBytes,now+22ms).progress==
          lb::Progress::ready && owner.flush(*second,now+22ms)
          && io.wire().starts_with("HTTP/1.1 403 "), "origin rejected by sole parser");
    check(io.wire().find(mockToken)==std::string_view::npos &&
          io.wire().find("Access-Control-")==std::string_view::npos,"no token echo or CORS");

    const auto third=owner.accept(*restarted,proof(*restarted,9005),now+25ms);
    if (!third) return 1;
    pending=owner.receive(*third,wire,lb::ReadState::finalBytes,now+25ms);
    check(pending.progress==lb::Progress::ready && owner.flush(*third,now+25ms)
          && io.wire().starts_with("HTTP/1.1 200 ")
          && io.wire().find("Cache-Control: no-store\r\n")!=std::string_view::npos
          && io.wire().find(R"("baseline":"neutral-v1","projectBound":false,"applied":false)")!=
             std::string_view::npos && io.lastClose==third->connection,"single neutral response then close");
    const int once=io.writes;
    check(!owner.flush(*third,now+25ms) && io.writes==once,"no reply replay");

    const auto extra=owner.accept(*restarted,proof(*restarted,9006),now+30ms);
    if (!extra) return 1;
    check(owner.receive(*extra,wire,lb::ReadState::moreMayArrive,now+30ms).progress==lb::Progress::ready,
          "terminal frame received");
    check(owner.receive(*extra,"x",lb::ReadState::moreMayArrive,now+30ms).progress==lb::Progress::closed &&
          !owner.flush(*extra,now+30ms) && io.writes==once,"tail before flush cancels");
    const auto oversized=owner.accept(*restarted,proof(*restarted,9007),now+30ms);
    if (!oversized) return 1;
    check(owner.receive(*oversized,std::string(lb::maxFrameBytes+1,'x'),lb::ReadState::moreMayArrive,
                        now+30ms).progress==lb::Progress::closed,"ingress cap before copy");

    const auto idle=owner.accept(*restarted,proof(*restarted,9008),now+40ms);
    if (!idle) return 1;
    owner.advance(now+40ms+lb::SessionOwner::idleLimit);
    check(!owner.isCurrent(*idle) && owner.isCurrent(*restarted),"idle deadline closes peer only");

    const auto slow=owner.accept(*restarted,proof(*restarted,9009),now+2s);
    if (!slow) return 1;
    for (const auto delta:{0ms,900ms,1800ms,2700ms,3600ms}) {
        check(owner.receive(*slow,"P",lb::ReadState::moreMayArrive,now+2s+delta).progress==
              lb::Progress::waiting,"synthetic bytes keep idle but not absolute deadline alive");
    }
    owner.advance(now+2s+lb::SessionOwner::connectionLimit);
    check(!owner.isCurrent(*slow),"absolute deadline despite partial progress");

    const auto wouldBlock=owner.accept(*restarted,proof(*restarted,9010),now+7s);
    if (!wouldBlock) return 1;
    io.emitComplete=false;
    check(owner.receive(*wouldBlock,wire,lb::ReadState::finalBytes,now+7s).progress==lb::Progress::ready &&
          !owner.flush(*wouldBlock,now+7s) && !owner.isCurrent(*wouldBlock),"one bounded write only");
    const int failedWrite=io.writes;
    check(!owner.flush(*wouldBlock,now+7s) && io.writes==failedWrite,"short write not queued or retried");

    owner.advance(now+20ms+lb::SessionOwner::sessionLimit);
    check(!owner.isCurrent(*restarted) && broker.revoked==*restarted,"expiry stops listener and revokes");
    return failures==0 ? 0 : 1;
}
