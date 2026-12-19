#include "apps/desktop/take_arrangement_save.hpp"
#include "core/use_case/wav.hpp"
#include <array>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <random>
#include <vector>
#if defined(__APPLE__) || defined(__linux__)
#include <csignal>
#include <sys/resource.h>
#endif

namespace a=voxgleam::desktop::take_arrangement_save;
namespace p=a::preview;
namespace x=a::edit;
namespace r=voxgleam::recording;
namespace raw=r::raw_input;
namespace fs=std::filesystem;
using a::SaveStatus;
namespace {
unsigned checks{};
void check(bool ok,const char* why) {
    if(!ok) throw std::runtime_error(why);
    ++checks;
}
struct Scratch {
    fs::path path;
    Scratch() {
        const auto root=fs::canonical(fs::temp_directory_path());
        std::random_device random;
        for(unsigned i=0;i<8;++i) {
            auto candidate=root/("vg-whole-mix-"+std::to_string(random()));
            if(fs::create_directory(candidate)) {path=std::move(candidate);return;}
        }
        throw std::runtime_error("fixture could not reserve temporary directory");
    }
    ~Scratch() {if(!path.empty()) {std::error_code e;fs::remove_all(path,e);}}
};
struct MemoryPairSink final : r::PrintedTakeSink {
    std::array<std::vector<char>,2> bytes;
    std::array<r::recovery::Sha256,2> sha;
    bool published{};
    bool appendPackedPairTrack(bool wet,std::span<const char> source) noexcept override try {
        bytes[wet].insert(bytes[wet].end(),source.begin(),source.end());sha[wet].update(source);return true;
    } catch(...) {return false;}
    r::TakeStatus publishPair(std::uint64_t frames) noexcept override try {
        for(unsigned i=0;i<2;++i) {
            auto& b=bytes[i];
            if(b.size()!=frames*3*(i+1)) return r::TakeStatus::writeFailed;
            const auto header=r::pcm24::header(48000,i+1,static_cast<std::uint32_t>(b.size()));
            if(b.size()%2) b.push_back(0);
            b.insert(b.begin(),header.begin(),header.end());
        }
        published=true;return r::TakeStatus::published;
    } catch(...) {return r::TakeStatus::writeFailed;}
    void abandon() noexcept override {published=false;}
};
constexpr std::array<float,5> mic{.25f,-.5f,.75f,.5f,-.25f};
constexpr a::Ticket ticket{51,19,1,91};
constexpr x::Frame origin=(x::Frame{1}<<40)+3;
std::optional<a::Pair> record(const fs::path& directory) {
    raw::Take take;
    const raw::Choice input{3,2,1,48000,1,0};
    const raw::Observation fresh{input,true,true,true};
    auto sink=std::make_shared<MemoryPairSink>();
    const auto lease=take.reserve(input,fresh,true);
    const raw::PrintedVocalProcessor fx{48000,0,nullptr,
      [](void*,r::Samples v,std::span<float> l,std::span<float> q) noexcept {
        for(std::size_t i=0;i<v.size();++i) {l[i]=v[i]*.5f;q[i]=-v[i]*.5f;}return true;
    }};
    check(lease==ticket.lease && take.prepared(lease,fresh) &&
          take.startPrinted(lease,directory/"in-memory-source",fresh,fx,sink),"use real paired writer without a device");
    const std::array<r::Samples,1> frames{mic};
    check(take.feed(lease,{3,2,origin,frames,true,false})==raw::Feed::queued && take.stop(lease) &&
          take.feed(lease,{3,2,origin+mic.size(),frames,true,false})==raw::Feed::stopBoundary,"one native-time stop");
    const auto sealed=take.close(lease,raw::Drain::closedAndDrained);
    check(sealed && sink->published && !fs::exists(directory/"in-memory-source"),"exact writer seal and no source file");
    return a::Pair::prepare(ticket,{ticket,raw::Drain::closedAndDrained,*sealed,48000,
        sink->sha[0].digest(),sink->sha[1].digest()},std::move(sink->bytes[0]),std::move(sink->bytes[1]));
}
std::vector<char> bytes(const fs::path& pth) {
    std::ifstream f(pth,std::ios::binary);
    check(bool(f),"read test output");
    return {std::istreambuf_iterator<char>(f),{}};
}
bool stageExists(const fs::path& parent) {
    for(const auto& item:fs::directory_iterator(parent))
        if(item.path().filename().string().starts_with(".voxgleam-pending-")) return true;
    return false;
}
void rejected(const a::Result& result,SaveStatus status,const char* why) {
    check(result.status==status && !result.file,why);
}
}

int main() try {
    Scratch dir;
    auto sealed=record(dir.path);
    check(bool(sealed),"authentic Pair from actual writer PCM digests");
    const auto stamp=p::sourceStamp(*sealed,ticket);
    check(bool(stamp),"actual paired source stamp");
    const std::array live{*stamp};
    const std::array clips{x::Clip{17,*stamp,{0,5},2}};
    auto editor=x::Editor::create(48000,clips,live);
    check(editor && editor->split(editor->revision(),17,4,live)==x::Status::ok &&
          editor->trim(editor->revision(),18,{5,7},live)==x::Status::ok,
          "split and trim real Editor preserve timeline gap");
    const std::array<float,4> bed{-.25f,.125f,.25f,-.125f};
    const a::BackingStamp backing{a::AudioRole::backing,22,4,48000,1,3,4};
    const a::Attenuation levels{.5,.5};
    const a::WholeArrangement key{202,editor->revision(),{1,8},ticket,*stamp,backing,levels};
    const a::Inputs inputs{202,*editor,*sealed,a::BackingRead{backing,{{48000,bed,{}},3}},levels};
    const a::Intent selected{{key,{19,320,dir.path/"arranged.wav",true}},true};
    const auto withName=[&](const char* name) {
        auto out=selected;
        out.approval.destination.path=dir.path/name;
        return out;
    };
    unsigned observed{};
    const auto current=[&]{++observed;return a::Observed{selected.approval,&*editor,&*sealed};};
    const auto out=a::saveNew(selected,inputs,current);
    check(out.status==SaveStatus::saved && out.file && out.file->approval==selected.approval &&
          out.file->rate==48000 && out.file->firstFrame==1 && out.file->frames==7 && observed==3 &&
          !stageExists(dir.path),"actual rerender and publish exact typed whole arrangement scope");
    // Entire WAV expected independently. Manual stereo frame values are
    // integer units of 1/16 FS after explicit 0.5 x Wet and backing gains.
    constexpr std::array<unsigned char,44> header{
        'R','I','F','F',78,0,0,0,'W','A','V','E','f','m','t',' ',16,0,0,0,
        1,0,2,0,0x80,0xbb,0,0,0,0x65,4,0,6,0,24,0,'d','a','t','a',42,0,0,0
    };
    std::vector<char> oracle(header.begin(),header.end());
    constexpr std::array<int,7> L{0,1,-4,1,4,-2,0},R{0,-1,0,1,0,0,0};
    for(unsigned i=0;i<L.size();++i) {
        for(const auto value:{L[i],R[i]}) {
            const auto bits=std::uint32_t(value*524288);
            for(unsigned s:{0u,8u,16u}) oracle.push_back(static_cast<char>((bits>>s)&0xffu));
        }
    }
    check(bytes(out.file->approval.destination.path)==oracle,"manual stereo PCM24 oracle matches every saved WAV byte");
    voxgleam::app::detail::WavSource reopen(out.file->approval.destination.path);
    check(reopen.info.channels==2 && reopen.info.totalFrames==7 && reopen.info.bits==24 &&
          reopen.decode({0,7},{},1).samples==std::vector<float>({0,-.0625f,0,.0625f,0,0,0}),
          "repo reader reopens exact Wet plus backing WAV");
    for(std::size_t i=0;i<mic.size();++i) {
        const auto dry=sealed->at(ticket,voxgleam::desktop::completed_vocal::Lane::rawInput,i);
        const auto wet=sealed->at(ticket,voxgleam::desktop::completed_vocal::Lane::printedVocal,i);
        check(dry && wet && dry->left==mic[i] && wet->left==mic[i]*.5f && wet->right==-mic[i]*.5f,
              "immutable original RAW/Wet unchanged");
    }
    check(bed==std::array<float,4>{-.25f,.125f,.25f,-.125f},"immutable backing unchanged");
    rejected(a::saveNew(selected,inputs,current),SaveStatus::alreadyExists,"never overwrite even identical export");

    auto attempt=withName("never.wav");
    const auto rejectedBeforeWrite=[&](auto change) {
        auto bad=attempt;change(bad.approval.arrangement);
        rejected(a::saveNew(bad,inputs,[&]{return a::Observed{attempt.approval,&*editor,&*sealed};}),
                 SaveStatus::stale,"exact immutable scope gate");
    };
    rejectedBeforeWrite([](auto& q){++q.editorInstance;});
    rejectedBeforeWrite([](auto& q){++q.revision;});
    rejectedBeforeWrite([](auto& q){++q.ticket.intent;});
    rejectedBeforeWrite([](auto& q){++q.ticket.lease;});
    rejectedBeforeWrite([](auto& q){++q.sealedWet.firstFrame;});
    rejectedBeforeWrite([](auto& q){++q.backing->revision;});
    rejectedBeforeWrite([](auto& q){++q.backing->startFrame;});
    rejectedBeforeWrite([](auto& q){q.gain.wet=.75;});
    attempt.explicitlySaveWholeArrangement=false;
    rejected(a::saveNew(attempt,inputs,[&]{return a::Observed{};}),SaveStatus::cancelled,"no implicit save");
    attempt.explicitlySaveWholeArrangement=true;
    auto currentFolder=attempt.approval;
    ++currentFolder.destination.folderIdentity;
    rejected(a::saveNew(attempt,inputs,[&]{return a::Observed{currentFolder,&*editor,&*sealed};}),
             SaveStatus::stale,"same display path cannot replace the bound chooser folder");
    auto differentEditor=x::Editor::create(48000,editor->clips(),live);
    rejected(a::saveNew(attempt,inputs,[&]{return a::Observed{attempt.approval,&*differentEditor,&*sealed};}),
             SaveStatus::stale,"the live editor object cannot be substituted");
    auto clippedExtent=attempt;
    clippedExtent.approval.arrangement.extent={3,8};
    const auto cropped=a::saveNew(clippedExtent,inputs,
                      [&]{return a::Observed{clippedExtent.approval,&*editor,&*sealed};});
    rejected(cropped,SaveStatus::renderRejected,"a partial extent must not pretend to save the whole arrangement");
    check(cropped.materialization==p::Status::invalidExtent,"reject silently cutting a retained piece");

    auto wrongRole=attempt;
    wrongRole.approval.arrangement.backing->role=a::AudioRole::alreadyMixed;
    auto oldMix=inputs;
    oldMix.backing->stamp.role=a::AudioRole::alreadyMixed;
    rejected(a::saveNew(wrongRole,oldMix,[&]{return a::Observed{wrongRole.approval,&*editor,&*sealed};}),
             SaveStatus::stale,"even matching identifiers cannot make a prior Mix a backing source");
    check(!fs::exists(attempt.approval.destination.path) && !stageExists(dir.path),"no unauthorized file or stage");

    const auto race=withName("race.wav");
    observed=0;
    rejected(a::saveNew(race,inputs,[&] {
        if(++observed==3) {
            std::ofstream winner(race.approval.destination.path);
            check(bool(winner<<"unchanged winner"),"insert late competing leaf in own fixture");
        }
        return a::Observed{race.approval,&*editor,&*sealed};
    }),SaveStatus::alreadyExists,"late no-replace beats prior absence");
    const auto retained=bytes(race.approval.destination.path);
    check(std::string(retained.begin(),retained.end())=="unchanged winner" && !stageExists(dir.path),
          "external winner untouched, hidden stage gone");
#if defined(__APPLE__) || defined(__linux__)
    const auto fault=withName("fault.wav");
    struct rlimit baseline{};
    check(::getrlimit(RLIMIT_FSIZE,&baseline)==0 && baseline.rlim_max>=64,"fault harness can cap write");
    const auto oldSignal=std::signal(SIGXFSZ,SIG_IGN);
    auto limit=baseline;limit.rlim_cur=64;
    check(oldSignal!=SIG_ERR && ::setrlimit(RLIMIT_FSIZE,&limit)==0,"actual Linux/macOS partial write threshold");
    const auto failed=a::saveNew(fault,inputs,[&]{return a::Observed{fault.approval,&*editor,&*sealed};});
    check(::setrlimit(RLIMIT_FSIZE,&baseline)==0,"restore fixture process write limit");
    std::signal(SIGXFSZ,oldSignal);
    rejected(failed,SaveStatus::failed,"actual short write cannot publish a partial arrangement");
    check(!fs::exists(fault.approval.destination.path) && !stageExists(dir.path),"partial derived WAV removed");
#endif

    const auto late=withName("stale-during-save.wav");
    observed=0;
    const auto oldEdit=a::saveNew(late,inputs,[&] {
        if(++observed==3) {
            check(stageExists(dir.path) && editor->undo(editor->revision(),live)==x::Status::ok,
                  "perform real arrangement edit after complete private stage, before final commit");
        }
        // Even an owner that accidentally repeats the old ticket must not
        // save it after the actual Editor revision changed.
        return a::Observed{late.approval,&*editor,&*sealed};
    });
    rejected(oldEdit,SaveStatus::stale,"direct live editor revision revokes staged output");
    check(observed==3 && !fs::exists(late.approval.destination.path) && !stageExists(dir.path) &&
          bytes(selected.approval.destination.path)==oracle,"stale save leaves only intact earlier artifact");
    std::cout<<checks<<" whole-arrangement explicit WAV save checks passed\n";
    return 0;
} catch(const std::exception& e) {
    std::cerr<<"FAIL "<<e.what()<<'\n';return 1;
}
