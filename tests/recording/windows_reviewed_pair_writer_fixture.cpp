// SPDX-License-Identifier: MIT
#include "core/recording/windows_reviewed_pair_writer_fixture.hpp"
#include <cstdlib>
#include <functional>
#include <iostream>
#include <thread>
#if defined(_WIN32) && defined(VOXGLEAM_ENABLE_WINDOWS_PRIVATE_PAIR_CANDIDATE)
#include <fstream>
#endif

namespace work=voxgleam::recording::windows_reviewed_pair_writer_fixture;
namespace rec=voxgleam::recording;
namespace gate=work::reviewed;
namespace h=gate::h;
namespace in=gate::in;
using in::Traffic;
namespace {
unsigned checks{};
void need(bool ok,const char* why) {
    if(!ok) {std::cerr<<"FAIL "<<why<<'\n';std::exit(1);}
    ++checks;
}
constexpr h::Id reviewAction=4,createAction=5,recordAction=6,view=7;
constexpr auto sourceFirst=(std::uint64_t{1}<<35)+13;
struct Access final:h::PermissionSource {
    h::Evidence read(const h::Offer& o) noexcept override {
        return {o.nonce,o.input.catalog,o.input.incarnation,13,h::Access::allowed};
    }
};
struct Cookie final:h::CookieOwner {bool revoke(h::Cookie c) noexcept override {return c==19;}};
struct Source final:gate::SourceAuthority {
    std::shared_ptr<const gate::ReviewedInput> exact;
    Access separate;
    std::shared_ptr<const gate::ReviewedInput> current() const noexcept override {return exact;}
    h::Evidence independentPermission(const h::Offer& o) noexcept override {return separate.read(o);}
};
struct Input {
    const in::act::InterfaceRow row{L"only-fixture-row",in::act::Source::exactActiveCaptureInterface};
    in::act::InterfaceDirectory catalog{std::span(&row,1)};
    std::shared_ptr<h::Broker> broker=std::make_shared<h::Broker>(
        std::make_shared<Cookie>(),std::make_shared<Access>(),true,h::ReviewMode::required);
    std::shared_ptr<Source> source=std::make_shared<Source>();
    h::Id attempt{};
    Input() {
        const auto choice=catalog.choose(1);
        need(bool(choice),"exact synthetic chosen row");
        attempt=broker->begin(*choice,{1,9,2,0,0,0},true);
        const auto offer=broker->claimActivation(attempt);
        need(bool(offer) && broker->maySubmit(attempt),"synthetic review offer");
        broker->completeActivation(attempt,19,broker->permission(*offer),h::Finish::unavailable);
        const auto loan=broker->claimReview(attempt,{reviewAction,view,true});
        if(!loan) std::abort();
        const auto review=broker->completeReview(*loan,h::ReviewFormat{48000,2,3});
        const auto start=broker->claimReviewedStart(attempt,{recordAction,view,true},reviewAction,1);
        need(bool(review) && bool(start),"normalized format, explicit capture lane");
        auto lease=broker->completeStart(start->exact,true,true);
        need(bool(lease),"retained exact broker identity");
        source->exact=std::make_shared<const gate::ReviewedInput>(
            gate::ReviewedInput{broker,*offer,std::move(*lease),*review,{recordAction,view,true},13});
    }
    ~Input() {
        broker->cancel(attempt);
        (void)broker->closedIssued(attempt,h::raw::Drain::closedAndDrained);
    }
};
struct Port final:in::Port {
    explicit Port(const Input& i):in::Port(Synthetic::pathOnlyFixture),input(i){}
    const Input& input;
    work::Session* session{};
    std::function<void()> onClose;
    unsigned starts{},gets{},releases{},closes{};
    bool borrowed{};
    in::AuthorizedIdentity identity() const noexcept override {
        const auto& exact=input.source->exact->issued.sameOffer;
        return {exact.target.pathForActivation(),exact.nonce,exact.input.catalog,exact.input.incarnation,true,true};
    }
    h::Access permission() const noexcept override {return h::Access::allowed;}
    rec::wasapi_raw::NativeFormat inspect() noexcept override {return {48000,2,8,true};}
    Traffic prepare() noexcept override {return Traffic::ready;}
    Traffic start() noexcept override {++starts;return Traffic::ready;}
    Traffic wait() noexcept override {return Traffic::ready;}
    Traffic packet(rec::wasapi_raw::PacketView& p) noexcept override {
        static constexpr std::array<float,4> sound{.125f,.5f,.375f,-.25f};
        if(borrowed || gets>=2) std::abort();
        borrowed=true;
        p={std::as_bytes(std::span(sound)),2,sourceFirst+gets*2,true,false,false};
        if(++gets==2) session->stop();
        return Traffic::packet;
    }
    bool release() noexcept override {
        if(!borrowed)return false;
        borrowed=false;++releases;return true;
    }
    h::raw::Drain closeAndDrain() noexcept override {
        if(borrowed)std::abort();
        ++closes;
        if(onClose)onClose();
        return h::raw::Drain::closedAndDrained;
    }
};
struct Opaque final:in::Port {
    in::AuthorizedIdentity identity() const noexcept override {std::abort();}
    h::Access permission() const noexcept override {std::abort();}
    rec::wasapi_raw::NativeFormat inspect() noexcept override {std::abort();}
    Traffic prepare() noexcept override {std::abort();}
    Traffic start() noexcept override {std::abort();}
    Traffic wait() noexcept override {std::abort();}
    Traffic packet(rec::wasapi_raw::PacketView&) noexcept override {std::abort();}
    bool release() noexcept override {std::abort();}
    h::raw::Drain closeAndDrain() noexcept override {std::abort();}
};
struct Print final:gate::pair::Printer {
    bool render(rec::wasapi_raw::SelectedBlock b,std::span<float> l,std::span<float> r) noexcept override {
        for(std::size_t i=0;i<b.mono.size();++i) {l[i]=b.mono[i]/2;r[i]=-b.mono[i]/2;}
        return true;
    }
};
struct Writer final:work::detail::Admission {
    const work::detail::FolderId measured;
    unsigned starts{},published{},abandoned{},trackWrites{};
    std::uint64_t firstFrame{};
    std::wstring leaf;
    std::atomic_uint revokes{};
    std::atomic_bool veto{},delayFirst{},firstEntered{},unblockFirst{};
    std::function<void()> inBegin,inPublish;
    explicit Writer(work::detail::FolderId measuredIn):measured(measuredIn){}
    struct Sink final:rec::PrintedTakeSink {
        Writer& w;
        explicit Sink(Writer& x):w(x){}
        bool appendPackedPairTrack(bool,std::span<const char>) noexcept override {
            ++w.trackWrites;return !w.veto.load();
        }
        rec::TakeStatus publishPair(std::uint64_t) noexcept override {return rec::TakeStatus::publishFailed;}
        rec::TakeStatus publishPairAt(std::uint64_t frame,std::uint64_t n) noexcept override {
            if(w.inPublish)w.inPublish();
            if(w.veto.load() || n!=2) return rec::TakeStatus::publishFailed;
            w.firstFrame=frame;++w.published;return rec::TakeStatus::published;
        }
        void abandon() noexcept override {++w.abandoned;}
    };
    work::detail::FolderId pinnedIdentity() const noexcept override {return measured;}
    std::shared_ptr<rec::PrintedTakeSink> begin(const gate::ChosenFolder& request,unsigned rate) noexcept override {
        if(veto.load() || rate!=48000 || work::detail::identity(request)!=measured) return {};
        ++starts;leaf=request.leaf;
        if(inBegin)inBegin();
        return std::make_shared<Sink>(*this);
    }
    void revoke() noexcept override {
        if(revokes.fetch_add(1)==0 && delayFirst.load()) {
            firstEntered.store(true);
            while(!unblockFirst.load()) std::this_thread::yield();
        }
        veto.store(true);
    }
};

gate::ChosenFolder sampleChoice() {return {view,17,createAction,31,71,{1,7,15},L"selected-take"};}
std::unique_ptr<work::Session> bindFake(const Input& a,const gate::ChosenFolder& folder,const std::shared_ptr<Writer>& writer) {
    work::CreatePress press(folder,true);
    return work::Session::bindInjectedFixture(a.source,a.source->exact,folder,press,writer);
}
void fakeProof() {
    Print print;
    {
        Input a;
        auto folder=sampleChoice();
        auto writer=std::make_shared<Writer>(work::detail::identity(folder));
        work::CreatePress displayOnly(folder,false);
        need(!work::Session::bindInjectedFixture(a.source,a.source->exact,folder,displayOnly,writer),
             "display-only review cannot authorize writes");
        work::CreatePress press(folder,true);
        auto session=work::Session::bindInjectedFixture(a.source,a.source->exact,folder,press,writer);
        need(bool(session) && !writer->starts,"bind remains read-only");
        need(!work::Session::bindInjectedFixture(a.source,a.source->exact,folder,press,writer),
             "a stale creation callback cannot reuse a consumed press");
        need(session->runFixture(std::make_shared<Opaque>(),print,true).status==in::Status::blocked &&
             !writer->starts,"opaque/native-shaped nonfixture port is rejected before any call");
        auto port=std::make_shared<Port>(a);
        port->session=session.get();
        auto wrongThread=in::Status::saved;
        std::thread other([&]{wrongThread=session->runFixture(port,print,true).status;});
        other.join();
        need(wrongThread==in::Status::blocked && !writer->starts && !port->starts,"wrong worker never consumes exact scope");
        folder.leaf=L"unrelated-mutable-caller-value"; // accepted snapshot is frozen
        need(session->runFixture(port,print,false).status==in::Status::missingStart && !writer->starts,
             "independent Record click required");
        const auto report=session->runFixture(port,print,true);
        need(report.status==in::Status::saved && writer->starts==1 && writer->published==1 &&
             writer->leaf==L"selected-take" && writer->trackWrites==2 && writer->firstFrame==sourceFirst &&
             port->gets==port->releases && port->closes==1,"exact frozen root and leaf seal once after positive close");
        need(session->runFixture(port,print,true).status==in::Status::missingStart && writer->starts==1,"no port or writer replay");
    }
    {
        Input a;
        const auto original=sampleChoice();
        auto alternate=original;
        alternate.folderId[0]++;
        alternate.leaf=L"other";
        work::CreatePress wrongNamed(original,true);
        auto other=std::make_shared<Writer>(work::detail::identity(alternate));
        need(!work::Session::bindInjectedFixture(a.source,a.source->exact,alternate,wrongNamed,other) &&
             !other->starts,"create gesture also binds exact volume, file ID and leaf");
        auto justOtherId=std::make_shared<Writer>(work::detail::identity(alternate));
        need(!bindFake(a,original,justOtherId) && !justOtherId->starts,"matching UI IDs never substitute native pinned object");
    }
    for(bool whileOpening:{true,false}) {
        Input a;
        const auto folder=sampleChoice();
        auto writer=std::make_shared<Writer>(work::detail::identity(folder));
        auto session=bindFake(a,folder,writer);
        need(bool(session),"fixture binds old scope");
        auto port=std::make_shared<Port>(a);
        port->session=session.get();
        auto revokeAndCheck=[&] {
            // Capture-owner invocation is intentional; no join/wait on the
            // writer is needed for the publication veto to be installed.
            session->revoke();
            need(writer->veto.load(),"direct exact scope veto before revoke returns");
        };
        if(whileOpening) writer->inBegin=revokeAndCheck;
        else writer->inPublish=revokeAndCheck;
        const auto report=session->runFixture(port,print,true);
        need(report.status!=in::Status::saved && writer->starts==1 && !writer->published &&
             writer->abandoned==1,"revoked stage is discarded exactly once");
        need(port->starts==(whileOpening?0u:1u),"late writer acquisition never starts the old port");
    }
    {
        Input old,newer;
        const auto oldChoice=sampleChoice();
        auto newChoice=oldChoice;
        ++newChoice.epoch;++newChoice.explicitCreate;++newChoice.folderId[0];
        // Keep the new create gesture distinct from both review and Record.
        ++newChoice.explicitCreate;
        auto oldWriter=std::make_shared<Writer>(work::detail::identity(oldChoice));
        auto newWriter=std::make_shared<Writer>(work::detail::identity(newChoice));
        auto oldSession=bindFake(old,oldChoice,oldWriter),newSession=bindFake(newer,newChoice,newWriter);
        need(bool(oldSession) && bool(newSession),"two distinct retained writer owners");
        oldWriter->delayFirst.store(true);
        std::thread first([&]{oldSession->revoke();});
        while(!oldWriter->firstEntered.load()) std::this_thread::yield();
        oldSession->revoke(); // must not wait for first request or its gate relay
        need(oldWriter->veto.load() && !newWriter->veto.load(),"second revoke returns with old veto, never redirects");
        oldWriter->unblockFirst.store(true);
        first.join();
        auto stale=std::make_shared<Port>(old);
        stale->session=oldSession.get();
        auto current=std::make_shared<Port>(newer);
        current->session=newSession.get();
        need(oldSession->runFixture(stale,print,true).status!=in::Status::saved &&
             !oldWriter->starts && !stale->starts,"old callback cannot start or fall back to newer selection");
        need(newSession->runFixture(current,print,true).status==in::Status::saved && newWriter->published==1,
             "old owner revoke cannot affect new writer");
    }
}

#if defined(_WIN32) && defined(VOXGLEAM_ENABLE_WINDOWS_PRIVATE_PAIR_CANDIDATE)
namespace id=rec::windows_destination_identity;
namespace disk=rec::windows_printed_vocal_destination;
struct PrivateRoot {
    std::filesystem::path path;
    explicit PrivateRoot(const std::filesystem::path& scratch,const wchar_t* label):path(scratch/label) {
        HANDLE token{};
        need(OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token)!=0,"fixture user SID");
        id::detail::Handle owner(token);
        alignas(TOKEN_USER) std::array<std::byte,sizeof(TOKEN_USER)+SECURITY_MAX_SID_SIZE> bytes{};
        DWORD count{};
        need(GetTokenInformation(owner.get(),TokenUser,bytes.data(),static_cast<DWORD>(bytes.size()),&count)!=0,
             "account-bound fixture");
        disk::native_pair::Security privateAcl;
        need(privateAcl.prepare(reinterpret_cast<TOKEN_USER*>(bytes.data())->User.Sid),"anonymous test denied");
        SECURITY_ATTRIBUTES attrs{sizeof(SECURITY_ATTRIBUTES),&privateAcl.descriptor,FALSE};
        need(CreateDirectoryW(path.c_str(),&attrs)!=0,"reserve one inaccessible-to-others local fixture folder");
    }
    ~PrivateRoot() {
        std::error_code ignore;
        std::filesystem::remove_all(path,ignore);
    }
};

std::vector<char> contents(const std::filesystem::path& p) {
    std::ifstream file(p,std::ios::binary);
    need(bool(file),"open only expected fixture file");
    return {std::istreambuf_iterator<char>(file),{}};
}
unsigned le24(const std::vector<char>& data,std::size_t index) {
    unsigned value=0;
    for(unsigned offset=0;offset<3;++offset)
        value|=static_cast<unsigned>(static_cast<unsigned char>(data.at(44+3*index+offset)))<<(8*offset);
    return value;
}

void nativeProof(const std::filesystem::path& scratch) {
    need(std::filesystem::is_empty(scratch),"new dedicated empty runner fixture root only");
    Print print;
    for(unsigned mode=0;mode<4;++mode) {
        Input input;
        const wchar_t* names[]{L"sealed",L"revoked",L"occupied",L"substitution"};
        PrivateRoot root(scratch,names[mode]);
        auto found=id::openExisting(root.path.native(),id::ReadScope::securityDescriptor);
        need(found.status==id::Status::ready && bool(found.directory),"actual pinned local fixed NTFS root");
        const auto exact=found.directory->current();
        if(!exact)std::abort();
        auto expected=sampleChoice();
        expected.volume=exact->volume;
        expected.folderId=exact->file;
        const auto final=root.path/expected.leaf;
        if(mode==2) {
            need(std::filesystem::create_directory(final),"reserve existing test destination");
            std::ofstream keep(final/L"unrelated.txt",std::ios::binary);
            keep<<"keep";
        }
        work::CreatePress press(expected,true);
        if(mode==3) {
            PrivateRoot replacement(scratch,L"other");
            auto other=id::openExisting(replacement.path.native(),id::ReadScope::securityDescriptor);
            need(bool(other.directory),"substitute another fully valid private NTFS pin");
            auto denied=work::Session::bindNativeFixture(input.source,input.source->exact,expected,press,
                                                        std::move(*other.directory));
            need(!denied && std::filesystem::is_empty(root.path) && std::filesystem::is_empty(replacement.path),
                 "exact approval cannot write to another real local NTFS directory");
            continue;
        }
        auto session=work::Session::bindNativeFixture(input.source,input.source->exact,expected,press,
                                                      std::move(*found.directory));
        need(bool(session),"explicit separate native admission on exact pinned folder");
        need(session->writerReceipt().outcome==work::publication::Outcome::unobserved,
             "binding an exact folder does not claim a terminal writer verdict");
        auto port=std::make_shared<Port>(input);
        port->session=session.get();
        if(mode==1) port->onClose=[&] {
            need(!std::filesystem::is_empty(root.path) && !std::filesystem::exists(final),"private native staging is uncommitted");
            // Cross-thread revocation installs the veto without touching the
            // serial owner or waiting for a writer that is currently staging.
            std::thread retire([&]{session->revoke();});
            retire.join();
        };
        auto result=session->runFixture(port,print,true);
        need(port->gets==port->releases && port->closes==1,"no packet borrow survives capture");
        const auto boundary=session->writerReceipt();
        need(mode==0?(boundary.outcome==work::publication::Outcome::verifiedPair && boundary.frames==2):
                     (boundary.outcome==work::publication::Outcome::confirmedNoRename && !boundary.frames),
             "the exact native session copies its writer witness, not generic status");
        session.reset();
        if(mode==0) {
            const auto raw=contents(final/L"raw.wav"),wet=contents(final/L"wet.wav");
            need(result.status==in::Status::saved && result.pair.frames==2 && raw.size()==50 && wet.size()==56 &&
                 raw[22]==1 && wet[22]==2 && le24(raw,0)==0x400000 && le24(raw,1)==0xe00000 &&
                 le24(wet,0)==0x200000 && le24(wet,1)==0xe00000 &&
                 le24(wet,2)==0xf00000 && le24(wet,3)==0x100000,"actual NTFS exact RAW/Wet bytes at only selected leaf");
            need(std::distance(std::filesystem::directory_iterator(root.path),std::filesystem::directory_iterator{})==1,
                 "success leaves exactly one paired folder");
        } else if(mode==1) {
            need(result.status!=in::Status::saved && std::filesystem::is_empty(root.path),
                 "late native veto cleans private stage and publishes neither track");
        } else {
            const auto keep=contents(final/L"unrelated.txt");
            need(result.status!=in::Status::saved && std::string(keep.begin(),keep.end())=="keep" &&
                 std::distance(std::filesystem::directory_iterator(root.path),std::filesystem::directory_iterator{})==1 &&
                 std::distance(std::filesystem::directory_iterator(final),std::filesystem::directory_iterator{})==1,
                 "native no-replace keeps existing destination untouched and cleans stage");
        }
    }
    need(std::filesystem::is_empty(scratch),"fixture cleanup after all authorized synthetic cases");
    std::cout<<"PASS actual NTFS exact approval, write, revoke, identity substitution and no-replace; synthetic transport only\n";
}
#endif
}

#if defined(_WIN32) && defined(VOXGLEAM_ENABLE_WINDOWS_PRIVATE_PAIR_CANDIDATE)
int wmain(int argc,wchar_t** argv) {
    if(argc!=2) {std::cerr<<"Pass one new dedicated empty runner NTFS path\n";return 1;}
    fakeProof();
    nativeProof(std::filesystem::canonical(argv[1]));
    std::cout<<"Windows reviewed writer handoff "<<checks<<" checks passed (synthetic only)\n";
}
#else
int main() {
    fakeProof();
    std::cout<<"Windows reviewed writer handoff "<<checks<<" checks passed (synthetic only)\n";
}
#endif
