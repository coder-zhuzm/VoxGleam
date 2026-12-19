// SPDX-License-Identifier: MIT
// Mounted under the real portable Bridge, no AUHAL, microphone or OS prompts.
#include "core/recording/mac_capture_bridge.hpp"
#include <cstdlib>
#include <iostream>

namespace rec=voxgleam::recording;
namespace y=rec::mac_linked_catalog;
namespace m=rec::mac_capture;
namespace raw=rec::raw_input;
namespace pg=rec::native_printed_vocal_destination;
namespace fd=pg::fd;
namespace nr=rec::native_paired_take_reader;
namespace nc=rec::native_paired_take_catalog;
namespace c=rec::paired_take_catalog;
namespace fs=std::filesystem;

namespace {
unsigned checks;
void check(bool ok,const char* why) {
    if(!ok) {std::cerr<<"FAIL "<<why<<'\n';std::exit(1);}++checks;
}
constexpr auto first=75012u, frames=5u;
const auto project=nr::detail::key(908,600),volume=nr::detail::key(10,100);
c::Address address(unsigned n) {return {project,nr::detail::key(n,642)};}

struct Authority final:y::ProjectAuthority {
    raw::Id intended{};
    bool live=true;
    mutable unsigned calls{},denyAt{};
    bool current(raw::Id intent) const noexcept override {
        return live && intent==intended && (++calls!=denyAt || !denyAt);
    }
};
struct Lease final:m::Bridge::TransportLease {
    bool live=true;
    bool current() const noexcept override {return live;}
};
struct Backend final:m::Backend {
    Backend(int root,std::shared_ptr<const nc::Store> exact):dir(root),store(std::move(exact)) {}
    m::ui::Access access() noexcept override {return permission;}
    bool request(std::weak_ptr<m::Prompt>) noexcept override {++prompts;return false;}
    m::endpoints::Snapshot readInputs() noexcept override {
        return {true,{{changedUid?"wrong":"stable",10,"Synthetic input",{1},{},m::endpoints::Transport::builtIn,48000}}};
    }
    bool supported(const rec::mac_raw::Selected& sampled) noexcept override {return sampled.input.input==10;}
    raw::RecordingKind recordingKind() const noexcept override {return raw::RecordingKind::rawAndPrintedVocal;}
    Open open(m::Id intent,const rec::mac_raw::Selected& selected,const fs::path& destination) noexcept override try {
        ++opens;
        source=selected.input;
        requestIntent=intent;
        const raw::Observation observed{source,true,true,true};
        writer=pg::Writer::begin({dir,true},destination,48000);
        epoch=take.reserve(source,observed,true);
        if(!epoch || !writer) return Open::mayOwn;
        if(withConfig) {
            authority=std::make_shared<Authority>();
            authority->intended=intent;
            auto armed=y::Armed::bind({intent,project,address(key).take,volume,1,store,authority},epoch,writer);
            if(!armed) return Open::mayOwn;
            pending.emplace(std::move(*armed));
        }
        const raw::PrintedVocalProcessor fx{48000,0,nullptr,[](void*,rec::Samples in,std::span<float> l,std::span<float> r) noexcept {
            for(std::size_t i=0;i<in.size();++i) {l[i]=in[i]*.5f;r[i]=-in[i];}return true;
        }};
        return take.prepared(epoch,observed) && take.startPrinted(epoch,destination,observed,fx,writer)?
            Open::entered:Open::mayOwn;
    } catch(...) {return Open::mayOwn;}
    bool stop() noexcept override {return take.stop(epoch);}
    void abort() noexcept override {take.revoke(epoch);service();}
    void service() noexcept override try {
        if(!epoch || held) return;
        const auto p=take.phase(epoch);
        if(p==raw::Phase::capturing || p==raw::Phase::stopping) {take.service(epoch);return;}
        if(auto closed=take.close(epoch,raw::Drain::closedAndDrained)) {
            result_.emplace(Result{requestIntent,*closed});
            if(pending) {
                if(auto handoff=std::move(*pending).seal(*closed,raw::Drain::closedAndDrained))
                    result_->linkedCatalog.emplace(std::move(*handoff));
                pending.reset();
            }
            if(writer) {
                if(auto view=writer->takeEvidence(*closed))
                    result_->vocalPair=std::make_shared<const pg::Evidence>(std::move(*view));
                writer.reset();
            }
            epoch=0;
        }
    } catch(...) {std::abort();}
    bool drained() const noexcept override {return !epoch;}
    std::optional<Result> result() noexcept override {
        if(result_) {
            if(onResult) onResult();
            onResult={};
        }
        return std::exchange(result_,std::nullopt);
    }
    raw::Feed block(std::uint64_t when) {
        const std::array<float,frames> a{-.5f,.75f,0.f,.875f,.125f};
        const std::array<rec::Samples,1> lanes{a};
        return take.feed(epoch,{source.input,source.incarnation,when,lanes,true,false});
    }
    int dir;
    unsigned opens{},prompts{},key{20};
    bool changedUid{},held{},withConfig=true;
    m::ui::Access permission=m::ui::Access::granted;
    std::shared_ptr<Authority> authority;
    std::function<void()> onResult;
    std::shared_ptr<const nc::Store> store;
private:
    raw::Take take;
    raw::Choice source;
    m::Id requestIntent{};
    raw::Id epoch{};
    std::shared_ptr<pg::Writer> writer;
    std::optional<y::Armed> pending;
    std::optional<Result> result_;
};
}

int main(int argc,char** argv) {
    if(argc!=2 || !fs::is_empty(argv[1])) return 2;
    const auto root=fs::canonical(argv[1]);
    const fd::Fd d(::open(root.c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW));
    check(d && ::mkdirat(d.get(),"catalog",0700)==0,"private synthetic root and independent catalog");
    const fd::Fd rr(::openat(d.get(),"catalog",O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW));
    auto pinned=nc::Store::pinAppPrivateDirectory(rr.get());check(bool(pinned),"authorized separate catalog FD");
    const auto store=std::make_shared<const nc::Store>(std::move(*pinned));
    auto fake=std::make_unique<Backend>(d.get(),store);
    auto& native=*fake;
    m::Bridge bridge(std::move(fake));
    const auto v=[&]{return bridge.view().version;};
    const auto setup=[&]{
        native.permission=m::ui::Access::granted;native.changedUid=false;
        bridge.appear();
        const auto rows=bridge.refresh(true);
        check(rows.size()==1 && bridge.choose(v(),rows.front().catalog,10,0),"choose exact synthetic input");
        const auto browse=bridge.chooseFolder(v(),true);
        check(browse && bridge.finishFolder(browse,root,true),"choose exact private output folder");
    };
    setup();
    check(!native.opens && !native.prompts,"explicit selection is inert");
    const auto begin=[&](const char* group,unsigned id) {
        auto t=std::make_shared<Lease>();native.key=id;
        check(bridge.start(v(),true,root/group,t) && native.block(first)==raw::Feed::queued,
            "approved synthetic bridge capture");
        check(!store->find(address(id)) && !fs::exists(root/group),"not exposed before close/drain");
        return t;
    };
    const auto seal=[&]{
        check(bridge.stop(v(),true) && native.block(first+frames)==raw::Feed::stopBoundary,"exact stop followed by drain");
    };

    const auto a=begin("valid",21);
    seal();
    native.held=true;bridge.tick();
    check(!bridge.mayLeave() && !store->find(address(21)) && !fs::exists(root/"valid"),"uncertain native drain holds registration");
    native.held=false;bridge.tick();
    check(bridge.mayLeave() && bridge.savedLinkedWrite(v())==c::Write::stored &&
          store->find(address(21)) && bridge.savedVocalPairAvailable(v()),"positive accepted close alone catalogs; review still available");
    const fd::Fd source(::openat(d.get(),"valid",O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW));
    const c::g::Scope choice{project,23,28,51};
    const nr::Choice review{choice,22,source.get(),volume,true};
    auto match=[&](const c::g::Scope& s,raw::Id t){return s==choice && t==22;};
    auto verified=nr::verifyChosen(review,*store,45,match);
    unsigned installed=0;
    check(verified && verified->adopt(*store,choice,22,45,match,[&](const c::r::Fields& f){
        if(f.firstFrame==first && f.frames==frames) ++installed;
    })==c::g::Status::approved && installed==1,"synthetic real recorder path to trusted linked reopen");

    const auto b=begin("revoked-project",22);
    seal();
    native.onResult=[&]{native.authority->live=false;}; // after native positive close and transfer creation
    bridge.tick();
    check(bridge.mayLeave() && !store->find(address(22)) && bridge.savedLinkedWrite(v())==c::Write::invalid &&
          fs::exists(root/"revoked-project/pair.receipt"),"project revocation never enrolls existing saved audio");

    const auto lateGuard=begin("revoked-on-commit",28);
    seal();
    native.onResult=[&]{native.authority->calls=0;native.authority->denyAt=3;};
    bridge.tick();
    check(bridge.mayLeave() && !store->find(address(28)) && bridge.savedLinkedWrite(v())==c::Write::invalid,
          "project authorization is rechecked after the writer's directory sync and before registry insertion");
    (void)lateGuard;

    const auto r=begin("revoked-transport",23);
    seal();
    native.onResult=[&]{r->live=false;};
    bridge.tick();
    check(bridge.mayLeave() && !store->find(address(23)) && !bridge.savedLinkedWrite(v()) &&
          fs::exists(root/"revoked-transport/raw.wav"),"late transport revocation no registration");

    setup();
    const auto d1=begin("revoked-tcc",24);
    seal();
    native.onResult=[&]{native.permission=m::ui::Access::denied;};
    bridge.tick();
    check(bridge.mayLeave() && !store->find(address(24)) && !bridge.savedLinkedWrite(v()),"late actual permission refusal no registration");

    setup();
    const auto e=begin("revoked-input",25);
    seal();
    native.onResult=[&]{native.changedUid=true;};
    bridge.tick();
    check(!store->find(address(25)) && !bridge.savedLinkedWrite(v()),"late UID replacement no registration");

    setup();
    const auto f=begin("cancelled",26);
    check(bridge.cancel(v(),true) && !store->find(address(26)) &&
          !fs::exists(root/"cancelled") && bridge.mayLeave(),"cancel cannot publish group or row");

    setup();native.withConfig=false;
    const auto g=begin("no-provider",27);
    seal();bridge.tick();
    check(bridge.mayLeave() && !store->find(address(27)) && !bridge.savedLinkedWrite(v()) &&
          fs::exists(root/"no-provider/wet.wav") && !fs::exists(root/"no-provider/pair.receipt"),"absent opt-in keeps two-track route");
    (void)a;(void)b;(void)d1;(void)e;(void)f;(void)g;
    std::cout<<"Mac linked capture handoff "<<checks<<" checks passed (synthetic, no devices)\n";
}
