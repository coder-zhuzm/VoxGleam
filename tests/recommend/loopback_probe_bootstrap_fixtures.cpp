// Source-only fixture. A fake launch driver and fake owner transport touch no
// processes, descriptors, executable files, credentials or sockets.
#include "apps/suggestion-loopback/first_party_probe_child.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <optional>
#include <span>
#include <string_view>

namespace {
namespace lb=voxgleam::recommend::loopback;
namespace rv=lb::rendezvous;
namespace b=rv::bootstrap;
using namespace std::chrono_literals;

constexpr b::Revision revision{1,2,3};
constexpr b::Digest imageDigest{4,5,6};
constexpr b::ObjectStamp executable{2,10},child{2,20},cleanup{2,30};
constexpr auto receipt=b::compiled::fixedProbeReceipt(b::Target::macArm64,40126,
    "0102030000000000000000000000000000000000",
    "0405060000000000000000000000000000000000000000000000000000000000");
static_assert(receipt.source==revision && receipt.sha256==imageDigest);
constexpr b::DecisionContext consent{b::Enable::approvedDeveloperProbe,37,1,lb::Time{}};
constexpr b::RetainedImage image{executable,receipt.artifact,receipt.target,revision,
                                 receipt.exactBytes,imageDigest,true,true};
constexpr b::LaunchFacts launched{child,executable,37,47,57,1,b::InheritedRole::solePrivateReader,
                                  true,true,true,true,true,true,true,true};
constexpr rv::PipeWitness privateRead{{37,57,47},true,true,true};
constexpr b::ChildContext childContext{{37,1,lb::Time{}},image,launched};

lb::Time now{};
int failures=0;
lb::Time time() noexcept { return now; }
bool fakeKey(lb::MutableKey out) noexcept { std::fill(out.begin(),out.end(),0x17); return true; }
void check(bool yes,std::string_view label) {
    if (!yes) { ++failures; std::cerr<<label<<'\n'; } // Only labels.
}

class Platform final : public b::NativeProofSource {
public:
    b::RetainedImage measured=image;
    b::LaunchFacts facts=launched;
    std::optional<b::LaunchFacts> observed=launched;
    b::Drain drain=b::Drain::pending;
    std::array<std::uint8_t,rv::packetBytes> handoff{};
    b::ObjectStamp stopped{},detached{},transferredImage{},released{};
    int opens{},starts{},writes{},closes{},stops{},drains{},detaches{},releases{};
    bool closeOk=true,missingLease=false;
    bool supportsFixedProbe(b::Target target) const noexcept override {
        return target==b::Target::macArm64;
    }
    std::optional<b::RetainedImage> retainFixedProbe() noexcept override { ++opens; return measured; }
    std::optional<b::Started> startFixedProbe(const b::RetainedImage&,const b::LaunchPlan&) noexcept override {
        ++starts;
        return b::Started{missingLease?b::ObjectStamp{}:cleanup,facts};
    }
    std::optional<b::LaunchFacts> observeExact(b::ObjectStamp c) const noexcept override {
        return c==cleanup?observed:std::nullopt;
    }
    std::size_t writeOriginalOnce(b::ObjectStamp c,rv::Bytes bytes) noexcept override {
        if (c!=cleanup || bytes.size()!=handoff.size()) return 0;
        ++writes;
        std::copy(bytes.begin(),bytes.end(),handoff.begin());
        return handoff.size();
    }
    bool closeOriginalWriter(b::ObjectStamp c) noexcept override {
        if (c!=cleanup) return false;
        ++closes;
        return closeOk;
    }
    void stopExact(b::ObjectStamp c) noexcept override { ++stops; stopped=c; }
    b::Drain drainOne(b::ObjectStamp) noexcept override { ++drains; return drain; }
    void detachForReaping(b::ObjectStamp run,b::ObjectStamp pin) noexcept override {
        ++detaches;
        detached=run;
        transferredImage=pin;
    }
    void releaseImage(b::ObjectStamp pin) noexcept override { ++releases; released=pin; }
};

class Transport final : public lb::LocalTransport {
public:
    int binds{},closes{};
    std::optional<lb::ListenerEvidence> bindDedicatedLoopback() noexcept override {
        ++binds;
        return lb::ListenerEvidence{11,{lb::Family::ipv4,{127,0,0,1},48147}};
    }
    void closeListener(lb::SocketId) noexcept override { ++closes; }
    void closePeer(lb::SocketId) noexcept override {}
    bool tryWrite(lb::SocketId,std::string_view) noexcept override { return false; }
};

class Reader final : public rv::ChildReader {
public:
    rv::PipeWitness proof=privateRead;
    int closes{};
    rv::PipeWitness witness() const noexcept override { return proof; }
    bool closeOwnedOnce() noexcept override { ++closes; return true; }
};

} // namespace

int main() {
    {
        b::DisabledPlatform unavailable;
        Transport io;
        b::DedicatedProbeSession session(receipt,unavailable,time,io,fakeKey);
        check(!session.start(consent) && io.binds==0,"unproved real targets fail closed");
    }
    for (const auto condition:{0,1,2,3,4,5}) {
        now={};
        Platform driver;
        Transport io;
        auto requested=consent;
        auto pinned=receipt;
        if (condition==0) requested.mode=b::Enable::off;
        if (condition==1) driver.measured.measuredSha256[31]^=1U;
        if (condition==2) driver.measured.measuredBytes++;
        if (condition==3) driver.measured.pinnedThroughExecution=false;
        if (condition==4) requested.expectedSessionGeneration=2;
        if (condition==5) pinned.artifact=b::Artifact::none;
        b::DedicatedProbeSession session(pinned,driver,time,io,fakeKey);
        check(!session.start(requested) && driver.starts==0 && driver.writes==0 && io.binds==0,
              "consent, exact receipt bytes/digest/source, fixed artifact, pin, and first generation");
    }
    for (const auto condition:{0,1,2,3,4,5,6,7,8}) {
        now={};
        Platform driver;
        Transport io;
        if (condition==0) driver.facts.executedImage.instance++;
        if (condition==1) driver.facts.inheritedCount=2;
        if (condition==2) driver.facts.provenNoOtherInheritor=false;
        if (condition==3) driver.facts.writerNeverInheritable=false;
        if (condition==4) driver.facts.unrelatedDescriptorsClosed=false;
        if (condition==5) driver.facts.bootstrapContextBound=false;
        if (condition==6) driver.facts.generation++;
        if (condition==7) driver.facts.fromOriginalAnonymousPair=false;
        if (condition==8) driver.facts.processLive=false;
        driver.observed=driver.facts;
        b::DedicatedProbeSession session(receipt,driver,time,io,fakeKey);
        check(!session.start(consent) && driver.starts==1 && driver.closes==1 &&
              driver.writes==0 && io.binds==0 && driver.stopped==cleanup,
              "no Wave4 witness for mismatched image, scope, instance, generation or descriptors");
        driver.drain=b::Drain::reaped;
        session.tick();
        check(session.phase()==b::Phase::reaped && driver.released==executable,"confirmed exact cleanup");
    }

    {
        now={};
        Platform driver;
        Transport io;
        b::DedicatedProbeSession session(receipt,driver,time,io,fakeKey);
        const auto grant=session.start(consent);
        if (!grant) { check(false,"synthetic complete checked launch"); return 1; }
        check(io.binds==1 && driver.writes==1 && driver.closes==1 &&
              session.beforeIo(*grant)!=nullptr,"verified evidence delivered through Wave4, not a hand-built witness");
        auto old=*grant;
        ++old.generation;
        check(!session.beforeIo(old) && driver.stops==0,"stale session event cannot stop this launch");

        Reader reader;
        b::FixedProbeChild probe(receipt,time);
        check(probe.bind(childContext,reader),"fixed synthetic child has independent native context");
        check(probe.receive(driver.handoff,rv::End::moreMayArrive)==b::ProbeResult::waiting &&
              probe.receive({},rv::End::verifiedEof)==b::ProbeResult::waiting &&
              reader.closes==1,"only EOF enables the known child; no credential retained or network");
        now+=500ms;
        check(probe.tick()==b::ProbeResult::acceptedNoUse,"bounded post-EOF probe result");

        ++driver.observed->process.instance; // Same diagnostic PID could have been reused.
        check(!session.beforeIo(*grant) && io.closes==1 && driver.stops==1 &&
              driver.stopped==cleanup,"replacement not treated as owned process or granted I/O");
        now+=b::stopDrainLimit;
        session.tick();
        check(session.phase()==b::Phase::detached && driver.detaches==1 &&
              driver.detached==cleanup && driver.transferredImage==executable &&
              driver.releases==0,"bounded drain transfers exact pending resources, not reported reaped");
        check(!session.start(consent) && driver.starts==1,"one launch per instance");
    }
    {
        now={};
        Platform driver;
        driver.closeOk=false;
        Transport io;
        b::DedicatedProbeSession session(receipt,driver,time,io,fakeKey);
        check(!session.start(consent) && driver.closes==1 && driver.writes==1 &&
              driver.stops==1 && io.closes==1,"failed writer close invalidates Wave4");
    }
    {
        now={};
        Reader reader;
        b::FixedProbeChild probe(receipt,time);
        auto wrong=childContext;
        ++wrong.retainedFacts.childInstance;
        check(!probe.bind(wrong,reader) && reader.closes==0,
              "wrong peer cannot adopt arbitrary inherited pipe");
    }
    return failures==0?0:1;
}
