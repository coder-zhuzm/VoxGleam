#include "core/recording/mac_capture_bridge.hpp"
#include <array>
#include <cstdlib>
#include <fstream>
#include <iostream>

namespace mc=voxgleam::recording::mac_capture;
namespace r=voxgleam::recording;
namespace raw=r::raw_input;
namespace pg=r::native_printed_vocal_destination;
namespace fs=std::filesystem;
using Status=pg::LongWetStatus;
unsigned checks=0;
void check(bool ok,const char* s) {if(!ok){std::cerr<<"FAIL "<<s<<'\n';std::exit(1);}++checks;}
struct Temp {
    Temp() {
        auto s=(fs::canonical(fs::temp_directory_path())/"vg-long-route-XXXXXX").string();
        if(!::mkdtemp(s.data())) throw std::runtime_error("mkdtemp");
        path=s;fd.reset(::open(path.c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW));
        if(!fd) throw std::runtime_error("open private fixture directory");
    }
    ~Temp(){std::error_code ec;fs::remove_all(path,ec);}
    fs::path path;pg::fd::Fd fd;
};
struct Backend final:mc::Backend {
    explicit Backend(const Temp& root):root(root){}
    const Temp& root;
    raw::RecordingKind recordingKind() const noexcept override {return raw::RecordingKind::rawAndPrintedVocal;}
    mc::ui::Access access() noexcept override {return permission;}
    bool request(std::weak_ptr<mc::Prompt>) noexcept override {return false;}
    mc::endpoints::Snapshot readInputs() noexcept override {
        return {true,{{"fixture",8,"Test", {1},{},mc::endpoints::Transport::builtIn,44100}}};
    }
    bool supported(const r::mac_raw::Selected&) noexcept override {return true;}
    Open open(mc::Id,const r::mac_raw::Selected&,const fs::path&) noexcept override {return Open::notOpened;}
    Open openWithLongWetOrigin(mc::Id id,const r::mac_raw::Selected& selected,const fs::path& to,mc::Opening key) noexcept override {
        take=std::make_unique<raw::Take>(); // like native Recorder, exercise numeric lease reuse
        intent=id;choice=selected.input;
        raw::Observation obs{choice,true,true,true};
        writer=pg::Writer::begin({root.fd.get(),true},to,choice.rate);
        lease=take->reserve(choice,obs,true);
        bound=mc::ScopedLongWetArchive::Bound::bind(wrongOrigin?std::make_shared<const mc::LongWetOpening>():key,id,lease,writer);
        const raw::PrintedVocalProcessor p{choice.rate,0,this,[](void*,r::Samples s,std::span<float> l,std::span<float> h) noexcept {
            for(std::size_t i=0;i<s.size();++i){l[i]=s[i]/2;h[i]=-s[i];}return true;
        }};
        return bound && take->prepared(lease,obs) && take->startPrinted(lease,to,obs,p,writer)?Open::entered:Open::mayOwn;
    }
    raw::Feed sample(std::uint64_t at,unsigned n) {
        for(unsigned i=0;i<n;++i)data[i]=float((at+i)%9)/16.f;
        const std::array<r::Samples,1> ch{{{data.data(),n}}};
        auto ret=take->feed(lease,{choice.input,choice.incarnation,at,ch,true,false});take->service(lease);
        return ret;
    }
    bool stop() noexcept override {return take->stop(lease);}
    void abort() noexcept override {take->revoke(lease);}
    bool drained() const noexcept override {return !lease;}
    std::optional<Result> result() noexcept override {return std::exchange(receipt,{});}
    void service() noexcept override {
        if(!lease || delayDrain) return;
        auto phase=take->phase(lease);
        if(phase==raw::Phase::capturing || phase==raw::Phase::stopping) return;
        if(auto closed=take->close(lease,raw::Drain::closedAndDrained)) {
            receipt=Result{intent,*closed};
            receipt->wetArchive=bound->finish(*closed);observed=receipt->wetArchive;
            if(auto e=writer->takeEvidence(*closed))receipt->vocalPair=std::make_shared<const pg::Evidence>(std::move(*e));
            lease=0;writer.reset();bound.reset();
            if(wrongFrames) {++receipt->take.firstFrame;++receipt->take.endFrame;}
        }
    }
    mc::ui::Access permission{mc::ui::Access::granted};
    bool wrongOrigin{},wrongFrames{},delayDrain{};
    mc::Id intent{},lease{};
    raw::Choice choice;
    std::array<float,1024> data;
    std::unique_ptr<raw::Take> take;
    std::shared_ptr<pg::Writer> writer;
    std::optional<mc::ScopedLongWetArchive::Bound> bound;
    std::optional<Result> receipt;
    std::weak_ptr<const mc::ScopedLongWetArchive> observed;
};
struct Lease final:mc::Bridge::TransportLease {bool current() const noexcept override{return true;}};
struct Case {
    Case():root(),bridge([this]{auto p=std::make_unique<Backend>(root);native=p.get();return p;}()) {
        bridge.appear();auto rows=bridge.refresh(true);check(rows.size()==1,"one input");
        check(bridge.choose(ver(),rows[0].catalog,8,0),"exact fixture input");
        auto id=bridge.chooseFolder(ver(),true);check(id && bridge.finishFolder(id,root.path,true),"explicit private folder");
    }
    mc::Id ver()const{return bridge.view().version;}
    void take(const char* label,unsigned frames) {
        check(bridge.start(ver(),true,root.path/label,std::make_shared<Lease>()),"explicit record");
        for(unsigned off=0;off<frames;) {
            auto len=std::min(1024u,frames-off);
            if(native->sample(700+off,len)!=raw::Feed::queued) throw std::runtime_error("sample");
            off+=len;
        }
        check(bridge.stop(ver(),true) && native->sample(700+frames,1)==raw::Feed::stopBoundary,"aligned stop");
        native->delayDrain=true;bridge.tick();check(!bridge.savedVocalPairSummary(ver()) && !bridge.mayLeave(),"held drain never admits");
        native->delayDrain=false;bridge.tick();check(bridge.mayLeave(),"registration drained");
    }
    Temp root;Backend* native{};mc::Bridge bridge;
};
bool equalFile(fs::path lhs,fs::path rhs) {
    if(fs::file_size(lhs)!=fs::file_size(rhs))return false;
    std::ifstream a(lhs,std::ios::binary),b(rhs,std::ios::binary);std::array<char,65536> x,y;
    do {a.read(x.data(),x.size());b.read(y.data(),y.size());
        if(a.gcount()!=b.gcount() || !std::equal(x.begin(),x.begin()+a.gcount(),y.begin()))return false;
    }while(a.gcount());return a.eof() && b.eof();
}
int main() try {
    Case c;auto& b=c.bridge;auto& root=c.root;
    auto save=[&](const auto& handle,const char* name,auto gate) {
        return handle->saveGuarded({52,root.fd.get(),root.path/name,true},[]{return true;},gate);
    };
    const auto now=[](auto commit){return commit();};
    constexpr unsigned full=44100*181+1;
    c.take("full",full);
    auto scope=*b.savedVocalPairSummary(c.ver()),wrong=scope;wrong.lease++;
    check(!b.savedVocalPairAvailable(c.ver()) && b.longWetArchiveAvailable(scope),"long archive even when short evidence refuses");
    check(!b.claimLongWetArchive(wrong,true) && !b.claimLongWetArchive(scope,false),"no stale/no-click claims");
    check(save(c.native->observed.lock(),"unclaimed.wav",now)==Status::stale && !fs::exists(root.path/"unclaimed.wav"),"native receipt alone cannot publish");
    auto longClaim=b.claimLongWetArchive(scope,true);check(longClaim && longClaim==b.claimLongWetArchive(scope,true),"stable publisher identity");
    check(longClaim->rate()==44100 && longClaim->frames()==full,"native shape");
    check(save(longClaim,"copy.wav",now)==Status::saved,"long guarded export");
    check(equalFile(root.path/"copy.wav",root.path/"full/wet.wav"),"all Wet file bytes identical");
    auto pending=b.chooseFolder(c.ver(),true);
    check(pending && save(longClaim,"stale.wav",now)==Status::stale && !fs::exists(root.path/"stale.wav"),"chooser invalidates old retained worker");
    check(b.finishFolder(pending,root.path,true),"restore folder");
    c.take("short",9);scope=*b.savedVocalPairSummary(c.ver());
    check(bool(b.takeSavedVocalPair(c.ver(),true)) && b.longWetArchiveAvailable(scope),"ordinary readback remains independent");
    auto shortClaim=b.claimLongWetArchive(scope,true);check(shortClaim!=nullptr,"short opt-in archive claim");
    auto revoked=save(shortClaim,"reject.wav",[&](auto commit){c.native->permission=mc::ui::Access::denied;b.tick();return commit();});
    check(revoked==Status::stale && !fs::exists(root.path/"reject.wav"),"revoked at exact commit window");
    c.native->permission=mc::ui::Access::granted;b.tick();
    check(!b.claimLongWetArchive(scope,true) && save(shortClaim,"retry.wav",now)==Status::stale,"permission restore does not resurrect");
    c.native->wrongOrigin=true;c.take("wrong-origin",9);
    check(!b.longWetArchiveAvailable(*b.savedVocalPairSummary(c.ver())),"another recorder origin refused");
    c.native->wrongOrigin=false;c.native->wrongFrames=true;c.take("wrong-frames",9);
    check(!b.longWetArchiveAvailable(*b.savedVocalPairSummary(c.ver())),"same size but wrong interval refused");
    c.native->wrongFrames=false;c.take("old-capture",9);
    auto old=b.claimLongWetArchive(*b.savedVocalPairSummary(c.ver()),true);
    check(old && b.start(c.ver(),true,root.path/"cancelled",std::make_shared<Lease>()),"next capture retires prior claim");
    check(save(old,"stale-old.wav",now)==Status::stale && c.native->sample(700,9)==raw::Feed::queued,
          "no prior output while recording new scope");
    check(b.cancel(c.ver(),true),"explicit cancel");
    c.native->service();b.tick();
    check(b.mayLeave() && !b.savedVocalPairSummary(c.ver()) && !fs::exists(root.path/"cancelled"),"cancel never promotes");
    c.take("last",9);scope=*b.savedVocalPairSummary(c.ver());auto last=b.claimLongWetArchive(scope,true);
    check(bool(last),"new generation can claim");b.leave();
    check(save(last,"departed.wav",now)==Status::stale && !b.claimLongWetArchive(scope,true),"leaving retires all copies");
    std::cout<<checks<<" Mac archive bridge checks passed (simulated input; real POSIX file I/O).\n";
    return 0;
} catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
