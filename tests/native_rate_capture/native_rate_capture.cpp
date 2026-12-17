#include "core/recording/native_rate_capture.hpp"
#include "core/use_case/publish.hpp"
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>

namespace capture=voxgleam::recording::native_rate_capture;
namespace detail=voxgleam::app::detail;
namespace fs=std::filesystem;
using namespace capture;

#define CHECK(x) do { if (!(x)) throw std::runtime_error(std::string(#x)+" at line "+std::to_string(__LINE__)); } while (false)

constexpr Id lease=32,destination=77;
constexpr Source headset{11,22,37,16000,3,1};
constexpr auto drained=Shutdown::streamAndCallbacksClosedAndEventsDrained;
constexpr std::array<float,3> first{0.75f,0.5f,0.25f};
constexpr std::array<float,3> selected{-0.5f,0.125f,1.25f};
constexpr std::array<float,3> other{0.95f,0.96f,0.97f};
constexpr std::array<Samples,3> lanes{first,selected,other};

Observation current(Source s=headset) { return {s,true,true,true}; }
PublicationProof approval(Source s=headset) { return {lease,destination,current(s),true}; }
Block block(Source s=headset,std::uint64_t frame=101) { return {lease,s,frame,lanes,true,false}; }
CloseProof boundary(Source s=headset,std::uint64_t frame=104) { return {lease,current(s),frame,true,drained}; }

struct Tree {
    fs::path path;
    Tree() {
        std::random_device rng;
        const auto temp=fs::temp_directory_path();
        for (unsigned i=0;i<12;++i) {
            auto attempt=temp/("vg-native-rate-"+std::to_string(rng())+"-"+std::to_string(rng()));
            if (fs::create_directory(attempt)) { path=std::move(attempt); return; }
        }
        throw std::runtime_error("could not reserve isolated test directory");
    }
    ~Tree() { if (!path.empty()) { std::error_code ec; fs::remove_all(path,ec); } }
    Tree(const Tree&)=delete;
};

// Controlled filesystem fixture only: Batch uses pathnames which are not
// proof that a real, user-selected folder has not been replaced. Do not
// extract this function as a production permission/chooser adapter.
template <typename StillCurrent>
bool writeFixture(ClosedTake& take,const fs::path& newDirectory,StillCurrent&& grant) {
    try {
        const auto before=grant();
        if (!take.canPublish(before)) return false;
        detail::Batch stage(newDirectory,false);
        {
            std::ofstream out(stage.create(filename),std::ios::binary);
            out.exceptions(std::ios::badbit|std::ios::failbit);
            if (!take.writeWav(out,before)) return false;
            out.close();
        }
        if (!take.canPublish(grant())) return false;
        stage.publish({});
        return true;
    } catch (...) { return false; }
}

std::string contents(const fs::path& p) {
    std::ifstream in(p,std::ios::binary);
    CHECK(in.good());
    return {std::istreambuf_iterator<char>(in),std::istreambuf_iterator<char>()};
}

std::uint32_t little(std::string_view bytes,std::size_t i,unsigned n) {
    CHECK(n<=4 && i+n<=bytes.size());
    std::uint32_t value{};
    for (unsigned k=0;k<n;++k) value|=std::uint32_t(static_cast<unsigned char>(bytes[i+k]))<<(k*8u);
    return value;
}

void checkWav(std::string_view bytes,unsigned rate,std::span<const std::uint32_t> codes) {
    const auto data=codes.size()*3;
    CHECK(bytes.size()==44+data+(data&1));
    CHECK(bytes.substr(0,4)=="RIFF" && little(bytes,4,4)==bytes.size()-8);
    CHECK(bytes.substr(8,8)=="WAVEfmt " && little(bytes,16,4)==16);
    CHECK(little(bytes,20,2)==1 && little(bytes,22,2)==1);
    CHECK(little(bytes,24,4)==rate && little(bytes,28,4)==rate*3);
    CHECK(little(bytes,32,2)==3 && little(bytes,34,2)==24);
    CHECK(bytes.substr(36,4)=="data" && little(bytes,40,4)==data);
    for (std::size_t i=0;i<codes.size();++i) CHECK(little(bytes,44+i*3,3)==codes[i]);
    if (data&1) CHECK(bytes.back()=='\0');
}

void format() {
    Tree tree;
    for (const auto hz:{8000u,16000u,24000u,32000u}) {
        auto source=headset;
        source.sampleRate=hz;
        CHECK(exactRate(hz)==hz);
        Writer w(lease,destination,source,current(source),true,true);
        CHECK(w.state()==State::accumulating && w.push(block(source))==Feed::accepted);
        auto take=w.close(boundary(source));
        CHECK(take && w.state()==State::completed);
        const auto info=take->format();
        CHECK(info.sampleRate==hz && info.storedChannels==1 && info.bitsPerSample==24);
        CHECK(info.selectedInputChannel==1 && info.clippedSamples==1);
        CHECK(info.firstFrame==101 && info.exclusiveEnd==104 && info.frames==3);
        const auto dir=tree.path/std::to_string(hz);
        CHECK(writeFixture(*take,dir,[&]{ return approval(source); }));
        CHECK(fs::is_regular_file(dir/filename) && !fs::exists(dir/"raw.wav"));
        constexpr std::array codes{0xC00000u,0x100000u,0x7FFFFFu};
        checkWav(contents(dir/filename),hz,codes);
        // Existing Analysis imports intentionally do not accept this format.
        bool refused=false;
        try { (void)detail::WavSource(dir/filename); }
        catch (const detail::Invalid&) { refused=true; }
        CHECK(refused);
    }
    for (const auto invalid:{0.,7999.99,16000.1,22050.,44100.,48000.,96000.,
                             std::numeric_limits<double>::quiet_NaN(),
                             std::numeric_limits<double>::infinity()}) CHECK(!exactRate(invalid));
}

void stopBoundary() {
    Tree tree;
    const auto dest=tree.path/"take";
    const auto tryWrite=[&](std::optional<ClosedTake> take) {
        return take && writeFixture(*take,dest,[]{ return approval(); });
    };
    Writer writer(lease,destination,headset,current(),true,true);
    auto late=block(); --late.lease;
    CHECK(writer.push(late)==Feed::ignored);
    CHECK(writer.push(block())==Feed::accepted);
    auto pending=boundary();
    pending.shutdown=Shutdown::unknown;
    CHECK(!tryWrite(writer.close(pending)) && fs::is_empty(tree.path));
    auto stale=boundary(); --stale.lease;
    CHECK(!tryWrite(writer.close(stale)) && fs::is_empty(tree.path));
    writer.revoke(lease-1);
    writer.cancel(lease-1);
    CHECK(writer.state()==State::accumulating);
    CHECK(writer.push(block(headset,104))==Feed::accepted);
    CHECK(tryWrite(writer.close(boundary(headset,107))));
    CHECK(writer.push(block(headset,107))==Feed::ignored);
    CHECK(!writer.close(boundary(headset,107)));
    constexpr std::array codes{0xC00000u,0x100000u,0x7FFFFFu,0xC00000u,0x100000u,0x7FFFFFu};
    checkWav(contents(dest/filename),headset.sampleRate,codes);
}

void faults() {
    Tree tree;
    const auto unsafe=tree.path/"never";
    const auto forbidden=[&](std::optional<ClosedTake> take) {
        CHECK(!take || !writeFixture(*take,unsafe,[]{ return approval(); }));
        CHECK(fs::is_empty(tree.path));
    };
    const auto refusedStart=[&](Source s,Observation o,bool gesture=true,bool exclusive=true) {
        Writer writer(lease,destination,s,o,gesture,exclusive);
        CHECK(writer.state()==State::unarmed && writer.push(block(s))==Feed::ignored);
        forbidden(writer.close(boundary(s)));
    };
    refusedStart(headset,current(),false);
    refusedStart(headset,current(),true,false);
    Writer noDestination(lease,0,headset,current(),true,true);
    CHECK(noDestination.state()==State::unarmed);
    forbidden(noDestination.close(boundary()));
    auto observation=current();
    observation.existingSystemPermission=false;
    refusedStart(headset,observation);
    observation=current(); observation.nativePlanarFloat32=false;
    refusedStart(headset,observation);
    auto source=headset; source.sampleRate=44100;
    refusedStart(source,current(source));
    source=headset; source.sampleRate=22050;
    refusedStart(source,current(source));
    source=headset; source.selectedChannel=3;
    refusedStart(source,current(source));
    Writer empty(lease,destination,headset,current(),true,true);
    forbidden(empty.close(boundary()));
    CHECK(empty.state()==State::noFrames);

    const auto refusedBlock=[&](Block bad,State why) {
        Writer writer(lease,destination,headset,current(),true,true);
        CHECK(writer.push(block())==Feed::accepted);
        CHECK(writer.push(bad)==Feed::rejected && writer.state()==why);
        forbidden(writer.close(boundary()));
    };
    refusedBlock(block(headset,103),State::frameGap); // repeated frame
    refusedBlock(block(headset,105),State::frameGap); // dropped frame
    auto bad=block(headset,104); bad.sourceClockKnown=false;
    refusedBlock(bad,State::frameGap);
    bad=block(headset,104); bad.discontinuity=true;
    refusedBlock(bad,State::frameGap);
    bad=block(headset,104); bad.source.sampleRate=24000;
    refusedBlock(bad,State::wrongSource);
    bad=block(headset,104); ++bad.source.incarnation;
    refusedBlock(bad,State::wrongSource);
    bad=block(headset,104); bad.channels=std::span(lanes).first(2);
    refusedBlock(bad,State::invalidBlock);
    const std::array<Samples,3> shortLane{first,selected,Samples(other).first(2)};
    bad=block(headset,104); bad.channels=shortLane;
    refusedBlock(bad,State::invalidBlock);
    const std::array notFinite{0.f,std::numeric_limits<float>::quiet_NaN(),1.f};
    const std::array<Samples,3> corrupt{first,notFinite,other};
    bad=block(headset,104); bad.channels=corrupt;
    refusedBlock(bad,State::nonFinite);

    for (unsigned scenario=0;scenario<6;++scenario) {
        Writer writer(lease,destination,headset,current(),true,true);
        CHECK(writer.push(block())==Feed::accepted);
        auto proof=boundary();
        auto expected=State::cancelled;
        switch (scenario) {
            case 0: writer.cancel(lease); break;
            case 1: writer.revoke(lease); expected=State::revoked; break;
            case 2: proof.current.existingSystemPermission=false; expected=State::revoked; break;
            case 3: proof.current.source.sampleRate=8000; expected=State::wrongSource; break;
            case 4: --proof.exclusiveEnd; expected=State::frameGap; break;
            case 5: proof.explicitlyStopped=false; break;
        }
        forbidden(writer.close(proof));
        CHECK(writer.state()==expected && !writer.close(boundary()));
    }
    Writer overflow(lease,destination,headset,current(),true,true);
    CHECK(overflow.push(block(headset,(std::numeric_limits<std::uint64_t>::max)()-1))==Feed::rejected);
    CHECK(overflow.state()==State::frameGap);
    forbidden(overflow.close(boundary()));

    // A lower-bandwidth session reaching the bounded prototype limit is
    // rejected whole, not published as a silently shortened take.
    source=headset; source.sampleRate=8000; source.inputChannels=1; source.selectedChannel=0;
    Writer limit(lease,destination,source,current(source),true,true);
    const std::array<float,Writer::maxBlockFrames> zero{};
    std::uint64_t pos{};
    const auto max=std::uint64_t(source.sampleRate)*Writer::maxSeconds;
    while (pos<max) {
        const auto n=static_cast<std::size_t>(std::min<std::uint64_t>(max-pos,zero.size()));
        const std::array<Samples,1> mono{Samples(zero).first(n)};
        CHECK(limit.push({lease,source,pos,mono,true,false})==Feed::accepted);
        pos+=n;
    }
    const std::array<Samples,1> extra{Samples(zero).first(1)};
    CHECK(limit.push({lease,source,pos,extra,true,false})==Feed::rejected && limit.state()==State::limit);
    forbidden(limit.close(boundary(source,pos)));
}

void publication() {
    Tree tree;
    const auto dest=tree.path/"take";
    const auto closed=[] {
        Writer writer(lease,destination,headset,current(),true,true);
        CHECK(writer.push(block())==Feed::accepted);
        auto take=writer.close(boundary());
        CHECK(take);
        return take;
    };
    auto take=closed();
    CHECK(fs::is_empty(tree.path));
    auto staleLease=approval(); --staleLease.lease;
    CHECK(!writeFixture(*take,dest,[&]{ return staleLease; }) && fs::is_empty(tree.path));
    CHECK(take->canPublish(approval())); // an old callback can't invalidate this lease
    for (unsigned invalidation=0;invalidation<4;++invalidation) {
        auto doomed=closed();
        auto invalid=approval();
        if (invalidation==0) invalid.exactDestinationCurrent=false;
        if (invalidation==1) ++invalid.destinationRevision;
        if (invalidation==2) invalid.current.source.sampleRate=24000;
        if (invalidation==3) doomed->revoke(lease);
        CHECK(!writeFixture(*doomed,dest,[&]{ return invalid; }) && fs::is_empty(tree.path));
        CHECK(!doomed->canPublish(approval())); // no revive on later permission/chooser refresh
    }
    for (const auto permission:{true,false}) {
        auto revokedAfterWriting=closed();
        unsigned calls{};
        CHECK(!writeFixture(*revokedAfterWriting,dest,[&]{
            auto auth=approval();
            if (++calls==2) {
                if (permission) auth.current.existingSystemPermission=false;
                else auth.exactDestinationCurrent=false;
            }
            return auth;
        }) && calls==2 && fs::is_empty(tree.path));
        CHECK(!revokedAfterWriting->canPublish(approval()));
    }
    std::ostringstream fail;
    fail.setstate(std::ios::badbit);
    CHECK(!take->writeWav(fail,approval()));
    std::ostringstream forbidden;
    CHECK(!take->writeWav(forbidden,staleLease) && forbidden.str().empty());

    // Inject a competing creator after all WAV bytes have been written.
    unsigned calls{};
    CHECK(!writeFixture(*take,dest,[&]{
        if (++calls==2) {
            CHECK(fs::create_directory(dest));
            std::ofstream sentinel(dest/filename,std::ios::binary);
            sentinel<<"existing";
            sentinel.close();
        }
        return approval();
    }) && calls==2);
    CHECK(contents(dest/filename)=="existing");
    CHECK(!writeFixture(*take,dest,[]{ return approval(); }));
    CHECK(contents(dest/filename)=="existing");
    CHECK(std::distance(fs::directory_iterator(tree.path),fs::directory_iterator{})==1);

    auto moved=std::move(*take);
    std::ostringstream stale;
    CHECK(!take->writeWav(stale,approval()) && stale.str().empty());
    auto done=tree.path/"valid-take";
    CHECK(writeFixture(moved,done,[]{ return approval(); }));
    constexpr std::array codes{0xC00000u,0x100000u,0x7FFFFFu};
    checkWav(contents(done/filename),headset.sampleRate,codes);
}

int main(int argc,char** argv) {
    static_assert(!std::is_default_constructible_v<ClosedTake>);
    static_assert(!std::is_copy_constructible_v<ClosedTake>);
    try {
        CHECK(argc==2);
        const std::string_view which=argv[1];
        if (which=="format") format();
        else if (which=="boundary") stopBoundary();
        else if (which=="faults") faults();
        else if (which=="publication") publication();
        else CHECK(false);
        std::cout<<"PASS "<<which<<"\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr<<"FAIL "<<e.what()<<"\n";
        return 1;
    }
}
