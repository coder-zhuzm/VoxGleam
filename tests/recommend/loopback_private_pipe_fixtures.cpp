// Memory-only synthetic fixture. Never creates a pipe, process, socket or key.
#include "core/recommend/loopback_private_pipe.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <optional>
#include <span>
#include <string_view>

namespace {
namespace lb=voxgleam::recommend::loopback;
namespace rv=lb::rendezvous;
using namespace std::chrono_literals;

constexpr rv::LaunchIdentity chosen{17,190,904};
constexpr rv::LaunchApproval allowed{rv::Decision::approvedOneFirstPartyLaunch,chosen,1,lb::Time{}};
constexpr rv::PipeWitness verified{chosen,true,true,true};
constexpr std::uint16_t port=48147;
constexpr lb::Endpoint localhost{lb::Family::ipv4,{127,0,0,1},port};

lb::Time now{};
int failures=0;
lb::Time fakeClock() noexcept { return now; }
bool dummyEntropy(lb::MutableKey out) noexcept {
    std::fill(out.begin(),out.end(),0x5c);
    return true;
}
void check(bool yes,std::string_view label) {
    if (!yes) { ++failures; std::cerr<<label<<'\n'; } // Labels only, no packet bytes.
}

class Supervisor final : public rv::LaunchSupervisor {
public:
    rv::LaunchIdentity live=chosen;
    bool sameLiveApprovedInstance(rv::LaunchIdentity identity) const noexcept override {
        return live==identity;
    }
};

class Writer final : public rv::ParentWriter {
public:
    rv::PipeWitness proof=verified;
    std::array<std::uint8_t,rv::packetBytes> capture{}; // Dummy fixture bytes only.
    std::size_t count=rv::packetBytes;
    int writes{},closes{};
    bool closesOk=true,passesDeadline=false;
    rv::PipeWitness witness() const noexcept override { return proof; }
    std::size_t tryWriteOnce(rv::Bytes bytes) noexcept override {
        ++writes;
        std::copy_n(bytes.begin(),std::min(bytes.size(),capture.size()),capture.begin());
        if (passesDeadline) now+=rv::handoffWindow;
        return count;
    }
    bool closeOwnedOnce() noexcept override { ++closes; return closesOk; }
};

class Reader final : public rv::ChildReader {
public:
    rv::PipeWitness proof=verified;
    int closes{};
    bool closesOk=true,passesDeadline=false;
    rv::PipeWitness witness() const noexcept override { return proof; }
    bool closeOwnedOnce() noexcept override {
        ++closes;
        if (passesDeadline) now+=rv::handoffWindow;
        return closesOk;
    }
};

class Client final : public rv::FirstPartyPreviewClient {
public:
    rv::PreviewEndpoint endpoint{};
    int receipts{},discards{};
    bool keyWasDummy{},accept=true;
    bool acceptPrivatePreview(rv::PreviewEndpoint route,lb::KeyView key) noexcept override {
        ++receipts;
        endpoint=route;
        keyWasDummy=std::all_of(key.begin(),key.end(),[](std::uint8_t b){return b==0x5c;});
        return accept;
    }
    void discardPrivatePreview() noexcept override { ++discards; }
};

class Transport final : public lb::LocalTransport {
public:
    int binds{},closes{},writes{};
    std::optional<lb::ListenerEvidence> bindDedicatedLoopback() noexcept override {
        ++binds;
        return lb::ListenerEvidence{20,localhost};
    }
    void closeListener(lb::SocketId) noexcept override { ++closes; }
    void closePeer(lb::SocketId) noexcept override {}
    bool tryWrite(lb::SocketId,std::string_view) noexcept override { ++writes; return true; }
};

struct ServerCase {
    Supervisor supervisor;
    Writer writer;
    Transport transport;
    rv::DedicatedPreviewOwner broker;
    lb::SessionOwner& owner;

    explicit ServerCase(rv::LaunchApproval approval=allowed) :
        broker(approval,supervisor,fakeClock,transport,dummyEntropy),owner(broker.transportOwner()) { now={}; }
};

void rejectedChild(const std::array<std::uint8_t,rv::packetBytes>& packet,std::string_view label) {
    now={};
    Reader reader;
    Client client;
    rv::PrivatePipeClient inbox(allowed,client,fakeClock);
    check(inbox.arm(reader),"prepare dedicated synthetic reader");
    check(inbox.feed(packet,rv::End::verifiedEof)==rv::Intake::rejected &&
          reader.closes==1 && client.receipts==0 && inbox.state()==rv::State::poisoned,label);
}

} // namespace

int main() {
    {
        auto notApproved=allowed;
        notApproved.decision=rv::Decision::absent;
        ServerCase off(notApproved);
        check(!off.broker.arm(off.writer) && !off.broker.start() && off.transport.binds==0,
              "default off without exact local consent");
    }
    {
        ServerCase paths;
        Writer wrong;
        ++wrong.proof.identity.clientInstance;
        check(!paths.broker.arm(wrong) && wrong.writes==0 && wrong.closes==0,
              "wrong process instance not adopted; caller still owns it");
        wrong.proof=verified;
        ++wrong.proof.identity.pipeInstance;
        check(!paths.broker.arm(wrong),"replacement pipe not adopted");
        wrong.proof=verified;
        ++wrong.proof.identity.generation;
        check(!paths.broker.arm(wrong),"wrong launch generation not adopted");
        wrong.proof=verified;
        wrong.proof.inheritedByOnlyApprovedChild=false;
        check(!paths.broker.arm(wrong),"descriptor-shaped object is not secure launch proof");
        check(paths.broker.arm(paths.writer),"correct proof accepted");
        check(!paths.broker.arm(wrong),"cannot replace an armed pipe");
        check(!paths.owner.start(lb::OptIn::confirmedForThisLocalClient,now) && paths.transport.binds==0,
              "direct bypass cannot bind without a pinned owner");
        ++paths.supervisor.live.clientInstance;
        check(!paths.broker.start() && paths.writer.closes==1 &&
              paths.writer.writes==0 && paths.broker.state()==rv::State::poisoned,
              "replacement before write poisons the rendezvous");
    }
    {
        ServerCase late;
        check(late.broker.arm(late.writer),"arm expiring launch");
        now+=rv::handoffWindow;
        check(!late.broker.start() && late.transport.binds==0 && late.writer.closes==1,
              "expiry at the handoff deadline");
    }
    {
        auto mismatch=allowed;
        mismatch.expectedSessionGeneration=2;
        ServerCase wrong(mismatch);
        check(wrong.broker.arm(wrong.writer) && !wrong.broker.start() &&
              wrong.writer.writes==0 && wrong.writer.closes==1 && wrong.transport.closes==1,
              "Wave3 generation mismatch closes without bearer");
    }
    for (const auto mode:{0,1,2}) {
        ServerCase failed;
        if (mode==0) failed.writer.count=rv::packetBytes-1;
        if (mode==1) failed.writer.closesOk=false;
        if (mode==2) failed.writer.passesDeadline=true;
        check(failed.broker.arm(failed.writer) && !failed.broker.start() &&
              failed.writer.writes==1 && failed.writer.closes==1 && failed.transport.closes==1 &&
              failed.broker.state()==rv::State::poisoned && !failed.broker.arm(failed.writer),
              "short write, failed close or deadline crossing never activates and cannot retry");
    }

    std::array<std::uint8_t,rv::packetBytes> captured{};
    {
        ServerCase success;
        check(success.broker.arm(success.writer),"arm first-party fixture");
        const auto active=success.broker.start();
        if (!active) return 1;
        captured=success.writer.capture;
        check(success.broker.state()==rv::State::delivered && success.writer.writes==1 &&
              success.writer.closes==1 && success.broker.beforeIo(*active),
              "only full frame and confirmed close allow listener activation");
        auto stale=*active;
        ++stale.generation;
        check(!success.broker.beforeIo(stale) && success.owner.isCurrent(*active),
              "stale owner callback cannot revoke current grant");
        auto otherOwner=ServerCase{};
        check(!otherOwner.broker.beforeIo(*active),"wrong owner instance is denied");
        ++success.supervisor.live.clientInstance;
        check(!success.broker.beforeIo(*active) && !success.owner.isCurrent(*active) &&
              success.transport.closes==1 && success.broker.state()==rv::State::revoked,
              "replacement after grant revokes active listener before I/O");
        check(!success.broker.arm(success.writer),"consumed rendezvous is not reusable");
    }

    {
        now={};
        Reader reader;
        Client client;
        rv::PrivatePipeClient inbox(allowed,client,fakeClock);
        check(inbox.arm(reader),"arm right synthetic read end");
        auto bytes=rv::Bytes(captured);
        check(inbox.feed(bytes.first(15),rv::End::moreMayArrive)==rv::Intake::awaiting &&
              inbox.feed(bytes.subspan(15),rv::End::moreMayArrive)==rv::Intake::awaiting &&
              client.receipts==0 && reader.closes==0,"a complete frame alone is not authority");
        check(inbox.feed({},rv::End::verifiedEof)==rv::Intake::admitted && client.receipts==1 &&
              reader.closes==1 && client.endpoint.ipv4LoopbackPort==port &&
              client.endpoint.sessionGeneration==1 && client.keyWasDummy,"confirmed EOF and close");
        check(inbox.feed({},rv::End::verifiedEof)==rv::Intake::ignored && client.receipts==1,
              "no decoder replay");
        now+=lb::SessionOwner::sessionLimit;
        inbox.expireHandoff();
        check(client.discards==1 && inbox.state()==rv::State::revoked,"client discards on local expiry");
    }
    for (const auto position:{0U,4U,5U,8U,16U}) {
        auto wrong=captured;
        wrong[position]^=1U;
        rejectedChild(wrong,"wrong magic / version / authority / launch / session");
    }
    auto wrong=captured;
    wrong[6]=wrong[7]=0;
    rejectedChild(wrong,"zero endpoint refused");
    wrong=captured;
    std::fill(wrong.begin()+24,wrong.end(),0);
    rejectedChild(wrong,"zero key refused");

    for (const auto mode:{0,1,2,3,4,5}) {
        now={};
        Reader reader;
        Client client;
        rv::PrivatePipeClient inbox(allowed,client,fakeClock);
        check(inbox.arm(reader),"arm separately scoped read failure");
        auto bytes=rv::Bytes(captured);
        rv::End ending=rv::End::verifiedEof;
        std::array<std::uint8_t,rv::packetBytes+1> oversized{};
        if (mode==0) bytes=bytes.first(bytes.size()-1);
        if (mode==1) bytes=oversized;
        if (mode==2) reader.closesOk=false;
        if (mode==3) reader.passesDeadline=true;
        if (mode==4) ++reader.proof.identity.pipeInstance;
        if (mode==5) ending=rv::End::failed;
        check(inbox.feed(bytes,ending)==rv::Intake::rejected && reader.closes==1 &&
              client.receipts==0 && inbox.state()==rv::State::poisoned,
              "short/trailing bytes, failed close/EOF, expiry, or replaced reader rejects");
    }
    return failures==0?0:1;
}
