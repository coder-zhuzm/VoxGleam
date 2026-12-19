#include "apps/desktop/completed_vocal_pair_snapshot.hpp"
#include "core/recording/mac_capture_bridge.hpp"
#include "core/recording/native_printed_vocal_destination.hpp"
#include <cstdlib>
#include <fstream>
#include <iostream>

namespace m=voxgleam::recording::mac_capture;
namespace r=voxgleam::recording;
namespace raw=r::raw_input;
namespace pg=r::native_printed_vocal_destination;
namespace view=voxgleam::desktop::completed_vocal;
namespace fs=std::filesystem;
namespace {
unsigned checks{};
void check(bool value,const char* what) {
    if (!value) {std::cerr<<"FAIL "<<what<<'\n'; std::exit(1);} ++checks;
}
struct Scratch {
    Scratch() {
        auto pattern=(fs::canonical(fs::temp_directory_path())/"vg-pair-readback-XXXXXX").string();
        check(::mkdtemp(pattern.data())!=nullptr,"isolated private root");
        path=pattern;
        fd.reset(::open(path.c_str(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC));
        check(bool(fd),"hold root without fallback");
    }
    ~Scratch() {std::error_code ec;fs::remove_all(path,ec);}
    fs::path path;
    pg::fd::Fd fd;
};
struct FakeBackend final : m::Backend {
    explicit FakeBackend(const Scratch& s):scratch(s) {}
    raw::RecordingKind recordingKind() const noexcept override {return raw::RecordingKind::rawAndPrintedVocal;}
    m::ui::Access access() noexcept override {return permission;}
    bool request(std::weak_ptr<m::Prompt>) noexcept override {return false;}
    m::endpoints::Snapshot readInputs() noexcept override {
        return {true,{{"one-uid",10,"Fixture microphone",{1},{},m::endpoints::Transport::builtIn,48000}}};
    }
    bool supported(const r::mac_raw::Selected&) noexcept override {return true;}
    Open open(m::Id request,const r::mac_raw::Selected& selected,const fs::path& route) noexcept override try {
        intent=request; choice=selected.input;
        const raw::Observation o{choice,true,true,true};
        writer=pg::Writer::begin({scratch.fd.get(),true},route,choice.rate);
        const raw::PrintedVocalProcessor render{choice.rate,0,this,[](void*,r::Samples a,std::span<float> l,std::span<float> b) noexcept {
            for(std::size_t i=0;i<a.size();++i) {l[i]=a[i]*.5f;b[i]=-a[i];} return true;
        }};
        lease=take.reserve(choice,o,true);
        return lease && writer && take.prepared(lease,o) && take.startPrinted(lease,route,o,render,writer)?Open::entered:Open::mayOwn;
    } catch (...) {return Open::mayOwn;}
    bool stop() noexcept override {return take.stop(lease);}
    void abort() noexcept override {take.revoke(lease);service();}
    bool drained() const noexcept override {return lease==0;}
    std::optional<Result> result() noexcept override {return std::exchange(receipt,std::nullopt);}
    raw::Feed sample(std::uint64_t at) noexcept {
        const std::array<float,3> a{.5f,-.25f,.75f}; const std::array<r::Samples,1> lanes{a};
        return take.feed(lease,{choice.input,choice.incarnation,at,lanes,true,false});
    }
    void service() noexcept override try {
        if (!lease) return;
        const auto p=take.phase(lease);
        if (p==raw::Phase::capturing || p==raw::Phase::stopping) {take.service(lease);return;}
        if (const auto done=take.close(lease,raw::Drain::closedAndDrained)) {
            const auto id=std::exchange(lease,0);
            receipt.emplace(Result{intent+unsigned(wrongIntent),*done});
            if(writer && done->lease==id && !hideEvidence) {
                if(auto pin=writer->takeEvidence(*done)) {
                    check(!writer->takeEvidence(*done),"publisher transfers descriptors once");
                    receipt->vocalPair=std::make_shared<const pg::Evidence>(std::move(*pin));
                    weak=receipt->vocalPair;
                }
            }
            if(wrongLease) ++receipt->take.lease;
            writer.reset(); // snapshot handles must outlive the actual writer
        }
    } catch (...) { std::abort(); }
    const Scratch& scratch;
    bool hideEvidence{},wrongLease{},wrongIntent{};
    m::ui::Access permission{m::ui::Access::granted};
    m::Id intent{};
    raw::Id lease{};
    raw::Choice choice{};
    raw::Take take;
    std::optional<Result> receipt;
    std::shared_ptr<pg::Writer> writer;
    std::weak_ptr<const pg::Evidence> weak;
};
struct Transport final : m::Bridge::TransportLease { bool current() const noexcept override {return true;} };
void mount(m::Bridge& bridge,const Scratch& scratch) {
    bridge.appear(); const auto rows=bridge.refresh(true);
    check(rows.size()==1 && bridge.choose(bridge.view().version,rows[0].catalog,10,0),"selected exact fixture input");
    const auto req=bridge.chooseFolder(bridge.view().version,true);
    check(req && bridge.finishFolder(req,scratch.path,true),"explicit reviewed folder");
}
void begin(m::Bridge& bridge,FakeBackend& backend,const fs::path& path) {
    check(bridge.start(bridge.view().version,true,path,std::make_shared<Transport>()) &&
          backend.sample(700)==raw::Feed::queued,"start and write input-only fixture");
}
m::Id finish(m::Bridge& bridge,FakeBackend& backend) {
    check(bridge.stop(bridge.view().version,true) && backend.sample(703)==raw::Feed::stopBoundary,"explicit stop with exact timestamp");
    bridge.tick();
    return bridge.view().version;
}
std::vector<char> bytes(const fs::path& file) {
    std::ifstream input(file,std::ios::binary);
    check(bool(input),"fixture control bytes");
    return {std::istreambuf_iterator<char>(input),{}};
}
}
int main() {
    Scratch root;
    auto backend=std::make_unique<FakeBackend>(root);
    auto& src=*backend;
    m::Bridge bridge(std::move(backend)); mount(bridge,root);
    const auto a=root.path/"a"; begin(bridge,src,a);
    auto live=bridge.view().version;
    check(!bridge.takeSavedVocalPair(live,true),"recording does not expose audio");
    const auto version=finish(bridge,src);
    check(bridge.view().publishedVocalPair==a && bridge.view().publishedRaw.empty(),"saved pair is not RAW-only handoff");
    check(!bridge.takeSavedVocalPair(live,true) && !bridge.takeSavedVocalPair(version,false),"stale/no gesture");
    auto claim=bridge.takeSavedVocalPair(version,true);
    check(claim && claim->savedVersion==version && !bridge.takeSavedVocalPair(version,true),"one current explicit claim");
    const auto ref=src.weak;
    const view::Ticket ticket{1,claim->intent,claim->take.lease,claim->savedVersion};
    const auto originals=std::array{bytes(a/"raw.wav"),bytes(a/"wet.wav")};
    auto pair=view::preparePinnedPair(ticket,ticket,claim->take,*claim->evidence);
    check(pair && bridge.savedVocalPairCurrent(version),"typed evidence -> pinned worker -> current control");
    const auto dry=pair->at(ticket,view::Lane::rawInput,1),wet=pair->at(ticket,view::Lane::printedVocal,1);
    check(dry && wet && dry->left==-.25f && dry->right==-.25f && wet->left==-.125f && wet->right==.25f,"read only exact RAW/Wet and stereo");
    check(bytes(a/"raw.wav")==originals[0] && bytes(a/"wet.wav")==originals[1],"read did not modify either WAV");
    auto wrong=ticket; ++wrong.savedVersion;
    check(!view::preparePinnedPair(ticket,wrong,claim->take,*claim->evidence),"reject stale scope before worker read");
    auto bad=claim->take; ++bad.firstFrame; ++bad.endFrame;
    check(!view::preparePinnedPair(ticket,ticket,bad,*claim->evidence),"reject wrong timeline despite same rate, size, lease");
    std::stop_source cancel; cancel.request_stop();
    check(!view::preparePinnedPair(ticket,ticket,claim->take,*claim->evidence,cancel.get_token()),"cancellation before read");
    fs::rename(a/"wet.wav",a/"detached"); fs::copy_file(a/"detached",a/"wet.wav");
    check(!view::preparePinnedPair(ticket,ticket,claim->take,*claim->evidence),"no substitution of identical wet samples with wrong inode");
    claim.reset();
    check(ref.expired(),"immutable snapshot carries no descriptor ownership");
    const auto b=root.path/"b"; begin(bridge,src,b);
    check(!bridge.savedVocalPairCurrent(version),"new recording invalidates old completion");
    const auto bVersion=finish(bridge,src);
    auto bClaim=bridge.takeSavedVocalPair(bVersion,true); check(bool(bClaim),"claim second group");
    const view::Ticket bTicket{1,bClaim->intent,bClaim->take.lease,bClaim->savedVersion};
    fs::rename(b,root.path/"moved"); fs::create_directory(b);
    check(!view::preparePinnedPair(bTicket,bTicket,bClaim->take,*bClaim->evidence),"moved group is unavailable; no path re-open");
    src.permission=m::ui::Access::denied;
    check(!bridge.savedVocalPairCurrent(bVersion),"TCC withdrawal invalidates already delivered claim");
    src.permission=m::ui::Access::granted;
    check(!bridge.savedVocalPairCurrent(bVersion),"grant return cannot revive old playback authority");
    const auto c=root.path/"c"; begin(bridge,src,c); const auto cv=finish(bridge,src);
    const auto dispose=src.weak;
    check(bridge.savedVocalPairAvailable(cv) && !dispose.expired(),"controller retains positive unclaimed group");
    bridge.leave();
    check(!bridge.savedVocalPairCurrent(cv) && dispose.expired(),"hide/dispose drops unread capabilities");
    mount(bridge,root);
    const auto tamper=root.path/"tamper"; begin(bridge,src,tamper); bridge.tick();
    auto staging=fs::path{};
    for(const auto& item:fs::directory_iterator(root.path)) if(item.path().filename().string().starts_with(".voxgleam-paired-pending-")) staging=item.path();
    check(!staging.empty(),"fixture finds its isolated pending dir for integrity fault");
    {std::fstream touched(staging/"wet.wav",std::ios::binary|std::ios::in|std::ios::out);touched.seekp(44);touched.put(2);check(bool(touched),"inject pre-seal PCM change with valid file shape");}
    const auto tv=finish(bridge,src);
    auto badClaim=bridge.takeSavedVocalPair(tv,true); check(bool(badClaim),"fixture preserved metadata before publish");
    const view::Ticket tTicket{1,badClaim->intent,badClaim->take.lease,badClaim->savedVersion};
    check(!view::preparePinnedPair(tTicket,tTicket,badClaim->take,*badClaim->evidence),"same-size pre-seal PCM rewrite mismatches writer's original digest");
    src.hideEvidence=true;
    const auto no=root.path/"no-proof"; begin(bridge,src,no);const auto nv=finish(bridge,src);
    check(bridge.view().publishedVocalPair==no && !bridge.takeSavedVocalPair(nv,true),"saved status is not readback authority");
    const auto summary=bridge.savedVocalPairSummary(nv);
    check(summary && summary->frames==3 && summary->rate==48000 && summary->intent && summary->lease &&
          summary->savedVersion==nv && !bridge.savedVocalPairSummary(nv-1),"current saved metadata survives missing evidentiary capabilities");
    src.hideEvidence=false; src.wrongLease=true;
    begin(bridge,src,root.path/"wrong");const auto wv=finish(bridge,src);
    check(!bridge.takeSavedVocalPair(wv,true),"reject evidence from wrong lease");
    src.wrongLease=false; src.wrongIntent=true;
    begin(bridge,src,root.path/"late");const auto lv=finish(bridge,src);
    check(bridge.view().publishedVocalPair.empty() && !bridge.takeSavedVocalPair(lv,true) &&
          !bridge.savedVocalPairSummary(lv) && !bridge.savedVocalPairSummary(nv),"reject invalid intent and stale metadata entirely");
    src.wrongIntent=false;
    const auto eof=root.path/"abort";begin(bridge,src,eof);check(bridge.cancel(bridge.view().version,true),"cancel exact take");
    check(!bridge.savedVocalPairAvailable(bridge.view().version) && !fs::exists(eof),"aborted take never publishes partial output or handle");
    std::cout<<checks<<" paired readback checks passed\n";
}
