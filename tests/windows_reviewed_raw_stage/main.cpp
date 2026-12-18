#include "core/recording/windows_reviewed_raw_stage_fixture.hpp"
#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <random>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {
namespace rec=voxgleam::recording;
namespace id=rec::windows_destination_identity;
namespace raw=rec::raw_input;
using Stage=rec::windows_raw_stage::detail::IntegratedDirectoryStage;
namespace fs=std::filesystem;
constexpr std::uint64_t choiceEpoch=29, first=(1ull<<43)+7;
void need(bool ok,const char* why) {if(!ok)throw std::runtime_error(why);}
struct Temp {
    fs::path root;
    Temp() {
        const auto parent=fs::canonical(fs::temp_directory_path());
        for(unsigned i=0;i<8;++i) {
            auto p=parent/("vg-reviewed-stage-"+std::to_string(std::random_device{}()));
            if(fs::create_directory(p)) {root=std::move(p);return;}
        }
        throw std::runtime_error("cannot create isolated local directory");
    }
    fs::path existing(std::string_view leaf) const {
        auto p=root/std::string(leaf);
        need(fs::create_directory(p),"fixture directory must be newly provisioned by the test");
        return p;
    }
    ~Temp(){ if(!root.empty()){std::error_code e;fs::remove_all(root,e);} }
};
std::size_t entries(const fs::path& p) {
    return std::distance(fs::directory_iterator(p),fs::directory_iterator{});
}
std::vector<unsigned char> read(const fs::path& p) {
    std::ifstream in(p,std::ios::binary);need(bool(in),"expected exact raw.wav absent");
    return {std::istreambuf_iterator<char>(in),std::istreambuf_iterator<char>()};
}
struct Approved {
    id::Directory directory;
    id::StagingLease lease;
    id::EmptyFolderReceipt receipt;
};
Approved review(const fs::path& folder) {
    auto open=id::openExisting(folder.native());
    need(open.status==id::Status::ready && open.directory.has_value(),"pinned reviewed test directory");
    auto empty=open.directory->reviewDedicatedFolder(id::DedicatedChoice::ownerConfirmed,choiceEpoch);
    need(empty.status==id::DedicatedStatus::emptyNow && empty.receipt.has_value(),"dedicated empty receipt missing");
    auto action=open.directory->approveStaging(id::StagingApproval::ownerConfirmed);
    need(action.has_value(),"explicit worker action missing");
    auto upgraded=open.directory->openStaging(std::move(*action));
    need(upgraded.status==id::StagingStatus::ready && upgraded.lease.has_value() &&
         open.directory->stagingIdentity(*upgraded.lease).has_value() && entries(folder)==0,
         "same-ID opaque write lease failed or drew file authority before staging");
    return {std::move(*open.directory),std::move(*upgraded.lease),std::move(*empty.receipt)};
}

struct Session {
    const raw::Choice selected{1,7,4,44100,2,1};
    const raw::Observation seen{selected,true,true,true};
    const std::shared_ptr<std::atomic_bool> alive=std::make_shared<std::atomic_bool>(true);
    raw::Take take;
    raw::Id slot{};
    Session() {
        slot=take.reserve(selected,seen,true);
        need(slot && take.prepared(slot,seen),"synthetic input-only lease did not arm");
    }
    bool start(const fs::path& path,Approved ready,std::uint64_t epoch=choiceEpoch,
               Stage::WithdrawAtAdmission withdraw=Stage::WithdrawAtAdmission::none) {
        return Stage::start(take,slot,path,seen,std::move(ready.directory),std::move(ready.lease),
                            std::move(ready.receipt),epoch,alive,withdraw);
    }
    void seal(const fs::path& folder) {
        constexpr std::array<float,3> other{.5f,.5f,.5f},samples{-.25f,.5f,0.f};
        const std::array<rec::Samples,2> channels{other,samples};
        need(take.feed(slot,{selected.input,selected.incarnation,first,channels,true,false})==raw::Feed::queued &&
             take.stop(slot) &&
             take.feed(slot,{selected.input,selected.incarnation,first+3,channels,true,false})==raw::Feed::stopBoundary,
             "recording boundary missing");
        take.service(slot); // complete all packed bytes before testing the final commit
        need(take.phase(slot)==raw::Phase::sealed && !take.close(slot,raw::Drain::unknown) &&
             !fs::exists(folder/"raw.wav") && entries(folder)==1,
             "pre-drain publication or changed stage ownership");
    }
    std::optional<raw::Finished> drain() {return take.close(slot,raw::Drain::closedAndDrained);}
};
void valid(const Temp& temp) {
    const auto folder=temp.existing("selected-existing-take");
    Session recording;
    need(recording.start(folder,review(folder)),"valid exact tuple refused staging");
    recording.seal(folder);
    const auto done=recording.drain();
    need(done && done->writer.status==rec::TakeStatus::published &&
         done->firstFrame==first && done->endFrame==first+3 && done->writer.frames==3 &&
         entries(folder)==1,"dedicated folder did not receive exactly one closed take");
    const std::vector<unsigned char> wave{
      'R','I','F','F',46,0,0,0,'W','A','V','E','f','m','t',' ',16,0,0,0,
      1,0,1,0,0x44,0xac,0,0,0xcc,4,2,0,3,0,24,0,'d','a','t','a',9,0,0,0,
      0,0,0xe0,0,0,0x40,0,0,0,0};
    need(read(folder/"raw.wav")==wave,"composed route changed selected lane/header bytes");
}
void foreign(const Temp& temp) {
    const auto a=temp.existing("different-a"),b=temp.existing("different-b");
    {
        auto aa=review(a),bb=review(b);
        Session wrong;
        need(!wrong.start(a,{std::move(aa.directory),std::move(aa.lease),std::move(bb.receipt)}) &&
             entries(a)==0 && entries(b)==0,"foreign dedicated receipt opened a stage");
    }
    {
        auto aa=review(a),bb=review(b);
        Session wrong;
        need(!wrong.start(a,{std::move(aa.directory),std::move(bb.lease),std::move(aa.receipt)}) &&
             entries(a)==0 && entries(b)==0,"foreign writable lease opened a stage");
    }
    {
        Session wrong;
        need(!wrong.start(a,review(a),choiceEpoch+1) && entries(a)==0,"wrong reviewed epoch opened a stage");
    }
    {
        auto aa=review(a);
        const auto newReceipt=aa.directory.reviewDedicatedFolder(id::DedicatedChoice::ownerConfirmed,choiceEpoch);
        need(newReceipt.receipt.has_value(),"fresh same-directory review on fixture");
        Session stale;
        need(!stale.start(a,std::move(aa)) && entries(a)==0,"superseded receipt reused the latest scope");
    }
    {
        bool denied{};
        std::thread reassigned([&a,&denied,old=review(a)]() mutable {
            Session foreignThread;
            denied=!foreignThread.start(a,std::move(old));
        });
        reassigned.join();
        need(denied && entries(a)==0,"another owner adopted the old Windows staging lease");
    }
}
void withdraw(const Temp& temp) {
    for(const auto how:{Stage::WithdrawAtAdmission::dedicatedSelection,Stage::WithdrawAtAdmission::writableLease}) {
        const auto folder=temp.existing(how==Stage::WithdrawAtAdmission::dedicatedSelection?"withdrew-review":"withdrew-lease");
        Session recording;
        need(recording.start(folder,review(folder),choiceEpoch,how),"withdrawal fixture not armed");
        recording.seal(folder);
        const auto done=recording.drain();
        need(done && done->writer.status==rec::TakeStatus::publishFailed &&
             !done->writer.frames && entries(folder)==0,"withdrawn real Directory scope reached NT rename");
    }
    {
        const auto folder=temp.existing("withdrew-source");
        Session recording;
        need(recording.start(folder,review(folder)),"source withdrawal fixture not armed");
        recording.seal(folder);
        *recording.alive=false;
        const auto done=recording.drain();
        need(done && done->writer.status==rec::TakeStatus::publishFailed &&
             !done->writer.frames && entries(folder)==0,"withdrawn capture authority reached publication");
    }
}
void collision(const Temp& temp) {
    const auto folder=temp.existing("late-existing-raw");
    Session recording;
    need(recording.start(folder,review(folder)),"collision fixture not armed");
    recording.seal(folder);
    {
        std::ofstream prior(folder/"raw.wav",std::ios::binary);
        prior<<"existing";
        prior.close();
        need(bool(prior),"controlled late collision could not be established");
    }
    const auto done=recording.drain();
    need(done && done->writer.status==rec::TakeStatus::destinationExists && entries(folder)==1 &&
         read(folder/"raw.wav")==std::vector<unsigned char>{'e','x','i','s','t','i','n','g'},
         "final name was clobbered or stage leaked after collision");
}
}
int main() try {
    Temp temp;
    valid(temp);foreign(temp);withdraw(temp);collision(temp);
    std::puts("PASS existing dedicated Windows directory: real opaque receipt + AddFile lease adopted once, exact Stop/drain WAV, foreign/stale/owner rejected, post-Flush revoke and no overwrite");
    return 0;
} catch(const std::exception& e) {std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
