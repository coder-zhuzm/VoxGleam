// SPDX-License-Identifier: MIT
#include "core/recording/native_printed_vocal_destination.hpp"
#include <cstdlib>
#include <iostream>

namespace rec=voxgleam::recording;
namespace raw=rec::raw_input;
namespace pg=rec::native_printed_vocal_destination;
namespace fd=pg::fd;
namespace fs=std::filesystem;

#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
namespace nc=rec::native_paired_take_catalog;
namespace nr=rec::native_paired_take_reader;
namespace c=rec::paired_take_catalog;
namespace r=rec::paired_take_receipt;
using W=c::Write;
#if defined(__linux__) && defined(VG_TEST_FAIL_RECEIPT_IO)
static bool failReceiptWrite{},failDirectorySync{};
static bool injected{};
static ino_t partial{};
extern "C" ssize_t __real_write(int,const void*,std::size_t);
extern "C" int __real_fsync(int);
extern "C" ssize_t __wrap_write(int handle,const void* bytes,std::size_t n) {
    struct stat s{};
    if(failReceiptWrite && ::fstat(handle,&s)==0) {
        if(n==r::encodedBytes && !injected) {
            injected=true;partial=s.st_ino;return __real_write(handle,bytes,19);
        }
        if(partial==s.st_ino) {errno=EIO;return -1;}
    }
    return __real_write(handle,bytes,n);
}
extern "C" int __wrap_fsync(int handle) {
    struct stat s{};
    if(failDirectorySync && ::fstat(handle,&s)==0 && S_ISDIR(s.st_mode)) {
        injected=true;errno=EIO;return -1;
    }
    return __real_fsync(handle);
}
#endif
#endif

namespace {
unsigned checks;
void check(bool ok,const char* why) {
    if(!ok) {std::cerr<<"FAIL "<<why<<'\n';std::exit(1);}++checks;
}
constexpr auto rate=48000u;
constexpr std::uint64_t first=75001;
constexpr std::size_t count=7;
const raw::Choice input{11,3,42,rate,1,0};
const raw::Observation observed{input,true,true,true};
const raw::PrintedVocalProcessor printed{rate,0,nullptr,
    [](void*,rec::Samples input_,std::span<float> left,std::span<float> right) noexcept {
        for(std::size_t i=0;i<input_.size();++i) {left[i]=input_[i]*.25f;right[i]=-input_[i];}
        return true;
    }};
struct LegacySink final : rec::PrintedTakeSink {
    bool appendPackedPairTrack(bool wet,std::span<const char> bytes) noexcept override {
        (wet?wetBytes:rawBytes)+=bytes.size();return true;
    }
    rec::TakeStatus publishPair(std::uint64_t frames) noexcept override {
        ++calls;published=frames;return rec::TakeStatus::published;
    }
    void abandon() noexcept override {++unwound;}
    std::size_t rawBytes{},wetBytes{},calls{},unwound{};
    std::uint64_t published{};
};
struct Session final {
    raw::Take take;
    raw::Id lease;
    Session():lease(take.reserve(input,observed,true)) {
        check(lease && take.prepared(lease,observed),"prepare authorized synthetic lease");
    }
    void start(const fs::path& path,const std::shared_ptr<rec::PrintedTakeSink>& sink) {
        check(take.startPrinted(lease,path,observed,printed,sink),"start exact fixture sink");
        check(packet(first)==raw::Feed::queued,"first authoritative frame enters actual serializer");
    }
    [[nodiscard]] raw::Feed packet(std::uint64_t at) {
        const std::array<float,count> samples{-.25f,.5f,.375f,-.5f,.875f,-.125f,.0625f};
        const std::array<rec::Samples,1> lanes{samples};
        return take.feed(lease,{input.input,input.incarnation,at,lanes,true,false});
    }
    [[nodiscard]] raw::Finished seal() {
        check(take.stop(lease) && packet(first+count)==raw::Feed::stopBoundary,"exact later callback marks stop");
        check(!take.close(lease,raw::Drain::unknown),"unknown drain never publishes");
        auto done=take.close(lease,raw::Drain::closedAndDrained);
        check(bool(done),"positive test close");
        return *done;
    }
};

bool noStages(const fs::path& parent) {
    for(const auto& e:fs::directory_iterator(parent))
        if(e.path().filename().native().starts_with(".voxgleam-paired-pending-")) return false;
    return true;
}
void legacy(const fs::path& path,int d) {
    auto fake=std::make_shared<LegacySink>();
    Session direct;
    direct.start(path/"virtual-pair",fake);
    const auto stat=direct.seal();
    check(stat.writer.status==rec::TakeStatus::published && stat.firstFrame==first &&
          fake->rawBytes==count*3 && fake->wetBytes==count*6 &&
          fake->calls==1 && !fake->unwound && fake->published==count,
          "legacy virtual sink receives existing frame-only callback through delegate");
    const auto plain=pg::Writer::begin({d,true},path/"legacy",rate);
    check(bool(plain),"default pair writer");
    Session use;
    use.start(path/"legacy",plain);
    auto done=use.seal();
    check(done.writer.status==rec::TakeStatus::published && plain->takeEvidence(done).has_value() &&
          fs::exists(path/"legacy/raw.wav") && fs::exists(path/"legacy/wet.wav") &&
          !fs::exists(path/"legacy/pair.receipt") && noStages(path),"default pair unchanged (only 2 files)");
}

#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
const auto project=nr::detail::key(541,71),volume=nr::detail::key(811,1); // fixture-only independently supplied volume
c::Address address(unsigned id) {return {project,nr::detail::key(id,932)};}
pg::Writer::LinkPlan plan(unsigned id,raw::Id lease,const std::shared_ptr<const nc::Store>& store) {
    return {project,address(id).take,volume,1,lease,store};
}
void linked(const fs::path& path,int dir) {
    check(::mkdirat(dir,"registry",0700)==0,"private synthetic application store");
    const fd::Fd storeDir(::openat(dir,"registry",O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC));
    auto pinned=nc::Store::pinAppPrivateDirectory(storeDir.get());
    check(bool(pinned),"authorized independent store");
    const auto store=std::make_shared<const nc::Store>(std::move(*pinned));
    const auto make=[&](const char* name){auto w=pg::Writer::begin({dir,true},path/name,rate);check(bool(w),"create staged pair");return w;};
    {
        Session cap;
        const auto w=make("exact");
        check(w->armLinkedCatalog(plan(50,cap.lease,store)) &&
              !w->armLinkedCatalog(plan(51,cap.lease,store)),"admit only one exact enrollment intent");
        cap.start(path/"exact",w);
        check(!fs::exists(path/"exact") && !store->find(address(50)),"no group or row before sealed stop");
        const auto done=cap.seal();
        check(done.writer.status==rec::TakeStatus::published && done.firstFrame==first &&
              done.endFrame==first+count && fs::exists(path/"exact/pair.receipt") &&
              fs::exists(path/"exact/raw.wav") && fs::exists(path/"exact/wet.wav") &&
              !store->find(address(50)) && noStages(path),"three files committed together; no premature enrollment");
        check(w->registerLinked(done,raw::Drain::closedAndDrained)==W::stored && store->find(address(50)) &&
              w->registerLinked(done,raw::Drain::closedAndDrained)==W::invalid,"exact once after positive sealed completion");
        const fd::Fd picked(::openat(dir,"exact",O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC));
        const c::g::Scope scope{project,900,700,600};
        const nr::Choice review{scope,22,picked.get(),volume,true};
        const auto current=[&](auto seen,auto h){return seen==scope && h==22;};
        auto verified=nr::verifyChosen(review,*store,55,current);
        unsigned adopted{};
        check(verified && verified->adopt(*store,scope,22,55,current,[&](const r::Fields& fields){
            if(fields.firstFrame==first && fields.frames==count && fields.take==address(50).take) ++adopted;
        })==c::g::Status::approved && adopted==1,"actual linked reader validates exact first timestamp and ordered PCM");
        check(w->takeEvidence(done).has_value(),"existing bounded review still operational");
    }
    {
        Session aborted;
        const auto w=make("abort");
        check(w->armLinkedCatalog(plan(60,aborted.lease,store)),"arm aborted attempt");
        aborted.start(path/"abort",w);
        aborted.take.revoke(aborted.lease);
        const auto done=aborted.take.close(aborted.lease,raw::Drain::closedAndDrained);
        check(done && done->writer.status!=rec::TakeStatus::published &&
              w->registerLinked(*done,raw::Drain::closedAndDrained)==W::invalid &&
              !store->find(address(60)) && !fs::exists(path/"abort") && noStages(path),"revoked take publishes neither group nor catalog");
    }
    {
        Session colliding;
        const auto w=make("still-yours");
        check(w->armLinkedCatalog(plan(70,colliding.lease,store)),"arm conflicting target");
        colliding.start(path/"still-yours",w);
        check(::mkdirat(dir,"still-yours",0700)==0,"non-owned target appeared before exclusive commit");
        const auto done=colliding.seal();
        check(done.writer.status==rec::TakeStatus::destinationExists && !store->find(address(70)) &&
              fs::is_empty(path/"still-yours") && noStages(path),"existing target left intact; all three staged files cleaned");
    }
    {
        Session proof;
        const auto w=make("legacy-not-adopted");
        check(w->armLinkedCatalog(plan(90,proof.lease,store)),"arm wrong receipt candidate");
        proof.start(path/"legacy-not-adopted",w);
        auto done=proof.seal();check(done.writer.status==rec::TakeStatus::published,"known three files stay sealed");
        ++done.lease;
        check(w->registerLinked(done,raw::Drain::closedAndDrained)==W::invalid && !store->find(address(90)) &&
              fs::exists(path/"legacy-not-adopted/raw.wav"),"wrong lease cannot enroll; saved audio not undone");
    }
#if defined(__linux__) && defined(VG_TEST_FAIL_RECEIPT_IO)
    for(unsigned mode=0;mode<2;++mode) {
        const char* final=mode?"bad-stage-sync":"short-sidecar";
        Session fault;
        const auto w=make(final);
        check(w->armLinkedCatalog(plan(80+mode,fault.lease,store)),"arm synthetic sidecar fault");
        fault.start(path/final,w);
        injected=false;partial=0;failReceiptWrite=mode==0;failDirectorySync=mode==1;
        const auto done=fault.seal();
        failReceiptWrite=failDirectorySync=false;
        check(injected && done.writer.status==rec::TakeStatus::writeFailed && !fs::exists(path/final) &&
              !store->find(address(80+mode)) && noStages(path),"sidecar short-write/stage sync failure is all or none");
    }
    {
        Session proof;
        const auto w=make("parent-sync");
        check(w->armLinkedCatalog(plan(100,proof.lease,store)),"arm uncertain enrollment");
        proof.start(path/"parent-sync",w);
        const auto done=proof.seal();check(done.writer.status==rec::TakeStatus::published,"sealed group before failed registration");
        failDirectorySync=true;injected=false;
        const auto result=w->registerLinked(done,raw::Drain::closedAndDrained);
        failDirectorySync=false;
        check(injected && result==W::failed && !store->find(address(100)) &&
              fs::exists(path/"parent-sync/pair.receipt") &&
              fs::exists(path/"parent-sync/raw.wav") && fs::exists(path/"parent-sync/wet.wav"),
              "failed receipt-of-parent-sync leaves already saved audio but never enrolls");
    }
#endif
}
#endif
}

int main(int argc,char** argv) {
    if(argc!=2 || !fs::is_empty(argv[1])) return 2;
    const auto path=fs::canonical(argv[1]);
    const fd::Fd parent(::open(path.c_str(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC));
    check(bool(parent),"isolated root on private native volume");
    legacy(path,parent.get());
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
    linked(path,parent.get());
#endif
    std::cout<<"native linked pair writer "<<checks<<" checks passed\n";
}
