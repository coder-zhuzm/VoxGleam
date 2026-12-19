#include "core/recording/windows_pair_session.hpp"
#include <iostream>
#if defined(_WIN32) && defined(VOXGLEAM_ENABLE_WINDOWS_PRIVATE_PAIR_CANDIDATE)
#include "core/recording/windows_printed_vocal_destination.hpp"
#include <fstream>
#include <random>
#endif
#include <stdexcept>
#include <vector>

using namespace voxgleam::recording;
namespace p=windows_pair_session;
namespace in=windows_input_transport;
namespace wf=wasapi_raw;
void need(bool b,const char* msg){if(!b) throw std::runtime_error(msg);}
enum class Mode { ordinary, wrongRow, unknownMic, noDest, noWrite, failPrepare, failStart,
    revokeOnBorrow, revokeOnClose, invalidateDestinationOnClose, stopBeforeFirst, gapAtStop,
    missingStamp, releaseFailure, drainUnknown, boundaryTimeout, shortWet, invalidPrint, refusePrint, failSave, revokeOnRender, skipWrite, staleOnClose, stopAfterPrepare };
struct Shared {
    explicit Shared(Mode m):mode(m){}
    Mode mode; in::Control control; bool dest=true, closed{}, borrow{},badOrder{};
    unsigned prepare{}, starts{},gets{},rel{},close{},renders{},consumes{},abandons{},publishes{};
    std::vector<char> raw,wet;
};
struct Fake final:in::Port {
    explicit Fake(Shared& s):in::Port(Synthetic::pathOnlyFixture),s(s){}
    Shared& s;
    in::AuthorizedIdentity identity() const noexcept override {
        return {s.mode==Mode::wrongRow || (s.closed && s.mode==Mode::staleOnClose)?L"other":L"exact-device",15,3,2,true,true};
    }
    wf::Access permission() const noexcept override {
        return s.mode==Mode::unknownMic || (s.borrow && s.mode==Mode::revokeOnBorrow) ||
            (s.closed && s.mode==Mode::revokeOnClose)?wf::Access::unknown:wf::Access::allowed;
    }
    wf::NativeFormat inspect() noexcept override {return {48000,2,8,true};}
    in::Traffic prepare() noexcept override {
        ++s.prepare; if(s.mode==Mode::stopAfterPrepare) s.control.stop();
        return s.mode==Mode::failPrepare?in::Traffic::faulty:in::Traffic::ready;
    }
    in::Traffic start() noexcept override {++s.starts;return s.mode==Mode::failStart?in::Traffic::faulty:in::Traffic::ready;}
    in::Traffic wait() noexcept override {return s.mode==Mode::boundaryTimeout && s.gets?in::Traffic::idle:in::Traffic::ready;}
    in::Traffic packet(wf::PacketView& v) noexcept override {
        if(s.mode==Mode::boundaryTimeout && s.gets){s.control.stop();return in::Traffic::idle;}
        if(s.borrow||s.closed)s.badOrder=true;
        s.borrow=true; ++s.gets;
        static constexpr std::array<float,4> data{.9375f,.5f,-.9375f,-.25f};
        constexpr auto base=std::uint64_t{1}<<38;
        v={std::as_bytes(std::span(data)),2,base+2*(s.gets-1),s.mode!=Mode::missingStamp,false,false};
        if(s.gets==2){v.interleaved={};v.silent=true;}
        if(s.gets==3 || s.mode==Mode::stopBeforeFirst) {
            s.control.stop(); if(s.mode==Mode::gapAtStop)++v.position;
        }
        return in::Traffic::packet;
    }
    bool release() noexcept override {
        if(!s.borrow)s.badOrder=true;
        ++s.rel;s.borrow=false;
        return s.mode!=Mode::releaseFailure;
    }
    raw_input::Drain closeAndDrain() noexcept override {
        if(s.borrow)s.badOrder=true;
        ++s.close;
        s.closed=s.mode!=Mode::drainUnknown;
        if(s.mode==Mode::invalidateDestinationOnClose)s.dest=false;
        return s.closed?raw_input::Drain::closedAndDrained:raw_input::Drain::unknown;
    }
};
struct Writer final:PrintedTakeSink {
    explicit Writer(Shared& s):s(s){}
    Shared& s;
    bool appendPackedPairTrack(bool wet,std::span<const char> bytes) noexcept override {
        if(s.borrow||s.closed)s.badOrder=true;
        if(s.mode==Mode::shortWet && wet)return false;
        auto& out=wet?s.wet:s.raw; out.insert(out.end(),bytes.begin(),bytes.end()); return true;
    }
    TakeStatus publishPair(std::uint64_t frames) noexcept override {
        if(s.borrow||!s.closed||s.rel!=s.gets||frames!=4)s.badOrder=true;
        ++s.publishes;return s.mode==Mode::failSave?TakeStatus::publishFailed:TakeStatus::published;
    }
    void abandon() noexcept override {++s.abandons;}
};
struct Folder final:p::Destination {
    explicit Folder(Shared& s):s(s){}
    Shared& s;
    bool current() const noexcept override {return s.dest&&s.mode!=Mode::noDest;}
    std::shared_ptr<PrintedTakeSink> consume(unsigned rate) noexcept override {
        ++s.consumes;if(rate!=48000)s.badOrder=true;
        return s.mode==Mode::noWrite?nullptr:std::make_shared<Writer>(s);
    }
};
struct Print final:p::Printer {
    explicit Print(Shared& s):s(s){}
    Shared& s;
    bool render(wf::SelectedBlock b,std::span<float> l,std::span<float> r) noexcept override {
        if(s.borrow||s.closed)s.badOrder=true;
        ++s.renders; if(s.mode==Mode::refusePrint)return false;
        if(s.mode==Mode::revokeOnRender)s.control.revoke();
        for(size_t i=0;i<b.mono.size();++i) {
            l[i]=b.mono[i]*.5f;
            if(s.mode!=Mode::skipWrite)r[i]=s.mode==Mode::invalidPrint?NAN:-b.mono[i]*.25f;
        }
        return true;
    }
};
struct OpaquePort final:in::Port {
    unsigned calls{};
    in::AuthorizedIdentity identity() const noexcept override{return {};}
    wf::Access permission() const noexcept override{return wf::Access::allowed;}
    wf::NativeFormat inspect() noexcept override{++calls; return {};}
    in::Traffic prepare() noexcept override{++calls;return in::Traffic::faulty;}
    in::Traffic start() noexcept override{++calls;return in::Traffic::faulty;}
    in::Traffic wait() noexcept override{++calls;return in::Traffic::faulty;}
    in::Traffic packet(wf::PacketView&) noexcept override{++calls;return in::Traffic::faulty;}
    bool release() noexcept override{++calls;return false;}
    raw_input::Drain closeAndDrain() noexcept override{++calls;return raw_input::Drain::unknown;}
};
unsigned le24(const std::vector<char>& bytes,size_t i){
    unsigned w=0;for(unsigned j=0;j<3;++j)w|=static_cast<unsigned>(static_cast<unsigned char>(bytes.at(3*i+j)))<<(8*j);return w;
}
#if defined(_WIN32) && defined(VOXGLEAM_ENABLE_WINDOWS_PRIVATE_PAIR_CANDIDATE)
namespace disk=windows_printed_vocal_destination;
namespace did=windows_destination_identity;
struct NtfsFolder final:p::Destination {
    explicit NtfsFolder(Shared& state):s(state) {
        HANDLE raw{};
        need(OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&raw)!=0,"test identity");
        did::detail::Handle token(raw);
        alignas(TOKEN_USER) std::array<std::byte,sizeof(TOKEN_USER)+SECURITY_MAX_SID_SIZE> info{};
        DWORD n{};
        need(GetTokenInformation(token.get(),TokenUser,info.data(),static_cast<DWORD>(info.size()),&n)!=0,"test account SID");
        disk::native_pair::Security desc;
        need(desc.prepare(reinterpret_cast<TOKEN_USER*>(info.data())->User.Sid),"private folder ACL");
        SECURITY_ATTRIBUTES attrs{sizeof(SECURITY_ATTRIBUTES),&desc.descriptor,FALSE};
        auto parent=std::filesystem::canonical(std::filesystem::temp_directory_path());
        std::random_device random;
        for(int i=0;i<16;++i){
            auto fresh=parent/("vg-paired-flow-"+std::to_string(random()));
            if(CreateDirectoryW(fresh.c_str(),&attrs)){root=fresh;break;}
            need(GetLastError()==ERROR_ALREADY_EXISTS,"creating private fixture root");
        }
        need(!root.empty(),"reserved test folder");
        auto pinned=did::openExisting(root.native(),did::ReadScope::securityDescriptor);
        need(pinned.directory.has_value(),"local fixed NTFS required");
        scope=did::WindowsPairDevelopmentOwner::bind(std::move(*pinned.directory),7);
        need(bool(scope),"exact protected parent required");
    }
    ~NtfsFolder(){scope.reset();std::error_code e;if(!root.empty())std::filesystem::remove_all(root,e);}
    Shared& s; std::filesystem::path root;
    std::unique_ptr<did::WindowsPairDevelopmentOwner> scope;
    bool current() const noexcept override{return bool(scope)&&s.dest;}
    std::shared_ptr<PrintedTakeSink> consume(unsigned rate) noexcept override {
        auto intent=scope->authorize(did::WindowsPairDevelopmentOwner::Action::explicitlyApprovedDevelopmentCreation,7);
        if(!intent)return {};
        auto lease=scope->take(std::move(*intent),7);
        return lease?disk::Writer::begin(std::move(*lease),L"take",rate):nullptr;
    }
};
void checkNtfs(const in::Start& req) {
    for(auto mode:{Mode::ordinary,Mode::revokeOnClose,Mode::gapAtStop,Mode::drainUnknown}) {
        Shared s(mode);NtfsFolder folder(s);Print print(s);
        auto owner=std::make_unique<p::Owner>(true);auto port=std::make_shared<Fake>(s);
        auto result=owner->runFixture(req,s.control,port,folder,print);
        if(mode==Mode::ordinary){
            need(result.status==in::Status::saved&&result.pair.frames==4,"live filesystem commit");
            auto bytes=[&](const wchar_t* file){
                std::ifstream f(folder.root/L"take"/file,std::ios::binary);need(bool(f),"open committed file");
                return std::vector<char>(std::istreambuf_iterator<char>(f),{});
            };
            const auto raw=bytes(L"raw.wav"),wet=bytes(L"wet.wav");
            need(raw.size()==44+12&&wet.size()==44+24&&raw[22]==1&&wet[22]==2,"pair WAV shape");
            std::vector<char> r(raw.begin()+44,raw.end()), w(wet.begin()+44,wet.end());
            need(le24(r,0)==0x400000&&le24(r,1)==0xe00000&&!le24(r,2)&&!le24(r,3),"NTFS RAW data");
            need(le24(w,0)==0x200000&&le24(w,1)==0xf00000&&le24(w,2)==0xf00000&&le24(w,3)==0x080000,"NTFS Wet data");
            for(size_t i=4;i<8;++i)need(!le24(w,i),"NTFS silence");
        }else{
            need(result.status!=in::Status::saved && std::filesystem::is_empty(folder.root),"failed capture left a file");
            if(mode==Mode::drainUnknown){
                s.mode=Mode::ordinary;
                need(owner->retryDiscardAfterDrain()&&std::filesystem::is_empty(folder.root),"later drain cannot resurrect files");
            }
        }
    }
    std::cout<<"PASS actual NTFS writer composed with fake Windows packets: verified stereo/mono PCM, stop, stale/unknown-drain all-or-none\n";
}
#endif
int main()try{
    const std::array rows{in::act::InterfaceRow{L"exact-device",in::act::Source::exactActiveCaptureInterface}};
    in::act::InterfaceDirectory dir(rows);const auto selected=dir.choose(1);
    need(selected.has_value(),"exact row");
    const in::Start req{*selected,{9,2,3,48000,2,1},{},15,true};
    const std::pair<Mode,in::Status> modes[]={
        {Mode::ordinary,in::Status::saved},{Mode::wrongRow,in::Status::stale},
        {Mode::unknownMic,in::Status::permissionLost},{Mode::noDest,in::Status::destinationUnverified},
        {Mode::noWrite,in::Status::destinationUnverified},{Mode::failPrepare,in::Status::driverFailure},
        {Mode::failStart,in::Status::driverFailure},{Mode::stopAfterPrepare,in::Status::revoked},
        {Mode::revokeOnBorrow,in::Status::permissionLost},{Mode::revokeOnClose,in::Status::permissionLost},
        {Mode::staleOnClose,in::Status::stale},{Mode::invalidateDestinationOnClose,in::Status::destinationUnverified},
        {Mode::stopBeforeFirst,in::Status::empty},{Mode::gapAtStop,in::Status::packetFault},
        {Mode::missingStamp,in::Status::packetFault},{Mode::releaseFailure,in::Status::driverFailure},
        {Mode::drainUnknown,in::Status::quarantined},{Mode::boundaryTimeout,in::Status::noBoundary},
        {Mode::shortWet,in::Status::writerFailure},{Mode::invalidPrint,in::Status::writerFailure},
        {Mode::skipWrite,in::Status::writerFailure},{Mode::refusePrint,in::Status::packetFault},
        {Mode::failSave,in::Status::writerFailure},{Mode::revokeOnRender,in::Status::revoked}};
    for(auto [mode,expected]:modes) {
        Shared s{mode}; auto port=std::make_shared<Fake>(s);Folder dest(s);Print print(s);
        auto owner=std::make_unique<p::Owner>(true);
        const auto got=owner->runFixture(req,s.control,port,dest,print);
        need(got.status==expected,"unexpected run result");need(!s.badOrder&&s.gets==s.rel,"packet lifetime/order");
        if(mode==Mode::ordinary){
            need(s.renders==2&&s.gets==3&&s.starts==1&&s.close==1&&s.abandons==0,"exact stop boundary");
            need(s.publishes==1&&got.pair.frames==4&&s.raw.size()==12&&s.wet.size()==24,"two lanes");
            need(le24(s.raw,0)==0x400000&&le24(s.raw,1)==0xe00000&&le24(s.raw,2)==0&&le24(s.raw,3)==0,"selected lane");
            need(le24(s.wet,0)==0x200000&&le24(s.wet,1)==0xf00000&&le24(s.wet,2)==0xf00000&&le24(s.wet,3)==0x080000,"stereo print");
            for(size_t i=4;i<8;++i)need(!le24(s.wet,i),"silent packet");
            need(owner->runFixture(req,s.control,port,dest,print).status==in::Status::missingStart,"no reuse");
        } else {
            need(got.pair.frames==0,"no false published result");
            need(s.publishes==(mode==Mode::failSave?1u:0u),"unsealed pair published");
            if(s.prepare)need(s.abandons==1,"unpublished sink not torn down exactly once");
        }
        if(mode==Mode::drainUnknown){
            need(owner->quarantined()&&!owner->retryDiscardAfterDrain(),"quarantine not held");
            in::Control next;
            need(owner->runFixture(req,next,port,dest,print).status==in::Status::quarantined&&s.starts==1,"second start");
            s.mode=Mode::ordinary;
            need(owner->retryDiscardAfterDrain()&&!owner->quarantined()&&!s.publishes&&s.abandons==1,"retry must discard");
        }
        if(mode==Mode::noDest || mode==Mode::noWrite || mode==Mode::wrongRow || mode==Mode::unknownMic)
            need(!s.prepare&&!s.starts&&!s.gets,"guard started capture");
    }
    Shared s{Mode::ordinary};Folder dest(s);Print print(s);auto fake=std::make_shared<Fake>(s);
    auto off=std::make_unique<p::Owner>();auto enabled=std::make_unique<p::Owner>(true);
    need(off->runFixture(req,s.control,fake,dest,print).status==in::Status::blocked,"default");
    auto noClick=req;noClick.explicitStart=false;
    need(enabled->runFixture(noClick,s.control,fake,dest,print).status==in::Status::missingStart,"no click");
    const auto realLike=std::make_shared<OpaquePort>();
    need(enabled->runFixture(req,s.control,realLike,dest,print).status==in::Status::blocked&&!realLike->calls&&!s.consumes,"never admit native");
#if defined(_WIN32) && defined(VOXGLEAM_ENABLE_WINDOWS_PRIVATE_PAIR_CANDIDATE)
    checkNtfs(req);
#endif
    std::cout<<"PASS "<<std::size(modes)<<" lifecycle scenarios + default, explicit click and native admission closure\n";
    return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
