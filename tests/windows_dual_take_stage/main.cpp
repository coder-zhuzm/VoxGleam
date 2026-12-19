#include "core/recording/windows_printed_vocal_destination.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <random>
#include <stdexcept>
#include <thread>

namespace {
namespace vg=voxgleam::recording;
namespace id=vg::windows_destination_identity;
namespace pair=vg::windows_printed_vocal_destination;
namespace acl=vg::windows_folder_acl_observation;
namespace receipt=vg::windows_pair_publication;
namespace fs=std::filesystem;
using Owner=id::WindowsPairDevelopmentOwner;
using Status=vg::TakeStatus;
constexpr std::uint64_t generation=19, position=(1ull<<34)+24;
void require(bool yes,const char* why) {if(!yes) throw std::runtime_error(why);}
struct Temp final {
    fs::path path;
    Temp() {
        const auto root=fs::canonical(fs::temp_directory_path());
        std::random_device rand;
        for(unsigned i=0;i<16;++i) {
            auto next=root/("vg-ntfs-pair-"+std::to_string(rand()));
            if(fs::create_directory(next)){path=std::move(next);return;}
        }
        throw std::runtime_error("disposable fixture root unavailable");
    }
    ~Temp(){std::error_code ignored;fs::remove_all(path,ignored);}
};
struct User final {
    User() {
        HANDLE handle{};
        require(OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&handle)!=0,"test token only");
        const id::detail::Handle token(handle);
        DWORD size{};
        require(GetTokenInformation(token.get(),TokenUser,data.data(),static_cast<DWORD>(data.size()),&size)!=0,
                "fixture account SID");
        sid=reinterpret_cast<TOKEN_USER*>(data.data())->User.Sid;
        require(sid && IsValidSid(sid),"invalid synthetic SID");
    }
    User(const User&)=delete;User& operator=(const User&)=delete;
    alignas(TOKEN_USER) std::array<std::byte,sizeof(TOKEN_USER)+SECURITY_MAX_SID_SIZE> data{};
    PSID sid{};
};
// Only create a fresh folder under Temp. Do not inspect arbitrary folders,
// alter any existing DACL, impersonate users or enable a privilege.
fs::path makeRoot(const Temp& t,const wchar_t* leaf,PSID owner,PSID extra=nullptr) {
    const auto path=t.path/leaf;
    SECURITY_DESCRIPTOR sd{};
    alignas(ACL) std::array<BYTE,sizeof(ACL)+2*(sizeof(ACCESS_ALLOWED_ACE)+SECURITY_MAX_SID_SIZE)> storage{};
    auto* acl=reinterpret_cast<ACL*>(storage.data());
    require(InitializeAcl(acl,static_cast<DWORD>(storage.size()),ACL_REVISION) &&
        AddAccessAllowedAce(acl,ACL_REVISION,FILE_ALL_ACCESS,owner) &&
        (!extra || AddAccessAllowedAce(acl,ACL_REVISION,FILE_DELETE_CHILD,extra)) &&
        InitializeSecurityDescriptor(&sd,SECURITY_DESCRIPTOR_REVISION) &&
        SetSecurityDescriptorOwner(&sd,owner,FALSE) &&
        SetSecurityDescriptorDacl(&sd,TRUE,acl,FALSE) &&
        SetSecurityDescriptorControl(&sd,SE_DACL_PROTECTED,SE_DACL_PROTECTED),"fixture private DACL setup");
    SECURITY_ATTRIBUTES attrs{sizeof(SECURITY_ATTRIBUTES),&sd,FALSE};
    require(CreateDirectoryW(path.c_str(),&attrs)!=0,"fixture account-private directory creation");
    return path;
}
std::unique_ptr<Owner> bindExact(const fs::path& p,std::uint64_t epoch=generation) {
    auto read=id::openExisting(p.native(),id::ReadScope::securityDescriptor);
    require(read.status==id::Status::ready && read.directory.has_value(),"read-only fixed NTFS handle chain");
    return Owner::bind(std::move(*read.directory),epoch);
}
std::shared_ptr<pair::Writer> writer(Owner& owner,const wchar_t* leaf=L"take",
                                     std::shared_ptr<receipt::Witness> witness={}) {
    auto intent=owner.authorize(Owner::Action::explicitlyApprovedDevelopmentCreation,generation);
    require(intent.has_value(),"explicit dev intent");
    auto lease=owner.take(std::move(*intent),generation);
    require(lease.has_value(),"same-object protected parent creation lease");
    return pair::Writer::begin(std::move(*lease),leaf,48000,std::move(witness));
}
std::string read(const fs::path& p) {
    std::ifstream file(p,std::ios::binary);
    require(file.is_open(),"read verified fixture bytes");
    return {std::istreambuf_iterator<char>(file),std::istreambuf_iterator<char>()};
}
fs::path stageIn(const fs::path& root) {
    for(const auto& child:fs::directory_iterator(root))
        if(child.path().filename().native().starts_with(L".voxgleam-private-pair-")) return child.path();
    return {};
}
void verifyData(const fs::path& take) {
    constexpr char raw[]={'R','I','F','F',40,0,0,0,'W','A','V','E','f','m','t',' ',16,0,0,0,1,0,1,0,
        static_cast<char>(0x80),static_cast<char>(0xbb),0,0,static_cast<char>(0x80),0x32,2,0,
        3,0,24,0,'d','a','t','a',3,0,0,0,0,0,0x20,0};
    constexpr char wet[]={'R','I','F','F',42,0,0,0,'W','A','V','E','f','m','t',' ',16,0,0,0,1,0,2,0,
        static_cast<char>(0x80),static_cast<char>(0xbb),0,0,0,0x65,4,0,
        6,0,24,0,'d','a','t','a',6,0,0,0,0,0,0x40,0,0,static_cast<char>(0xe0)};
    require(read(take/L"raw.wav")==std::string(raw,sizeof(raw)) &&
        read(take/L"wet.wav")==std::string(wet,sizeof(wet)),"mono/stereo PCM24 bytes including padding");
}
vg::TakeConfig config(){return {48000,position,{true,false,true,false},false};}
void submit(vg::StemTake& take) {
    constexpr std::array<float,1> raw{.25f},left{.5f},right{-.25f};
    require(take.push({position,1,raw,{}, {left,right},{}}),"shared StemTake rejected synthetic aligned block");
}
void checkProtected(const fs::path& folder,PSID sid,bool directory) {
    const auto raw=CreateFileW(folder.c_str(),FILE_READ_ATTRIBUTES|READ_CONTROL|SYNCHRONIZE,
        FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT|(directory?FILE_FLAG_BACKUP_SEMANTICS:0),nullptr);
    id::detail::Handle handle(raw==INVALID_HANDLE_VALUE?nullptr:raw);
    const auto identity=id::detail::identity(handle.get());
    require(handle && identity,"native protected output readback");
    require(directory?acl::observe(handle.get(),*identity,sid).shape==acl::Shape::ownerOnlyTestShape:
                      pair::native_pair::ownerOnlyFile(handle.get(),sid),"protected explicit ACL not retained");
}
void run() {
    const User test;
    {
        Temp t;
        const auto root=makeRoot(t,L"scope",test.sid);
        auto owner=bindExact(root);
        require(bool(owner) && !owner->authorize(Owner::Action::none,generation) &&
                !owner->authorize(Owner::Action::explicitlyApprovedDevelopmentCreation,generation+1) &&
                fs::is_empty(root),"implicit or wrong generation armed");
        require(bool(owner),"bind private fixture root");
        auto out=writer(*owner);
        require(out && !stageIn(root).empty() && !fs::exists(root/L"take"),"no controlled staged pair");
        checkProtected(stageIn(root),test.sid,true);
        vg::StemTake take(root/L"take",config(),{},out);
        submit(take);
        const auto receipt=take.finish(position+1);
        require(receipt.status==Status::published && receipt.frames==1 && stageIn(root).empty(),"single group commit failed");
        owner->revoke();
        verifyData(root/L"take");
        checkProtected(root/L"take",test.sid,true);
        checkProtected(root/L"take"/L"raw.wav",test.sid,false);
        checkProtected(root/L"take"/L"wet.wav",test.sid,false);
        require(out->publishPair(1)!=Status::published,"repeat commit changed a published result");
    }
    {
        Temp t;
        const auto a=makeRoot(t,L"a",test.sid), b=makeRoot(t,L"b",test.sid);
        auto owner=bindExact(a), other=bindExact(b);
        require(owner && other,"distinct protected test roots");
        auto intent=owner->authorize(Owner::Action::explicitlyApprovedDevelopmentCreation,generation);
        require(intent && !other->take(std::move(*intent),generation) && !owner->take(std::move(*intent),generation) &&
                fs::is_empty(a) && fs::is_empty(b),"cross-folder/replayed intent accepted");
        auto cancelled=bindExact(a);
        auto provisional=cancelled->authorize(Owner::Action::explicitlyApprovedDevelopmentCreation,generation);
        require(provisional.has_value(),"active cancellable intent");
        cancelled->revoke();
        require(!cancelled->take(std::move(*provisional),generation) && fs::is_empty(a),"revoked before create");
    }
    {
        Temp t;
        alignas(DWORD) std::array<BYTE,SECURITY_MAX_SID_SIZE> broadSid{};
        DWORD size=static_cast<DWORD>(broadSid.size());
        require(CreateWellKnownSid(WinWorldSid,nullptr,broadSid.data(),&size)!=0,"contrast SID");
        const auto root=makeRoot(t,L"external-delete-child",test.sid,broadSid.data());
        require(!bindExact(root) && fs::is_empty(root),"parent with external FILE_DELETE_CHILD granted a scope");

        const auto changed=makeRoot(t,L"acl-change-only-disposable",test.sid);
        auto stagedOwner=bindExact(changed);
        require(bool(stagedOwner),"private contrast parent");
        auto click=stagedOwner->authorize(Owner::Action::explicitlyApprovedDevelopmentCreation,generation);
        require(click.has_value(),"intent for ACL contrast");
        auto lease=stagedOwner->take(std::move(*click),generation);
        require(lease.has_value(),"fixture writable lease for ACL contrast");

        // This synthetic state change is on the test's newly created
        // directory only; no settings, user scope or two-account activity.
        HANDLE raw=CreateFileW(changed.c_str(),WRITE_DAC|READ_CONTROL,
            FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
        id::detail::Handle update(raw==INVALID_HANDLE_VALUE?nullptr:raw);
        alignas(ACL) std::array<BYTE,sizeof(ACL)+2*(sizeof(ACCESS_ALLOWED_ACE)+SECURITY_MAX_SID_SIZE)> bytes{};
        auto* otherAcl=reinterpret_cast<ACL*>(bytes.data());
        require(update && InitializeAcl(otherAcl,static_cast<DWORD>(bytes.size()),ACL_REVISION) &&
                AddAccessAllowedAce(otherAcl,ACL_REVISION,FILE_ALL_ACCESS,test.sid) &&
                AddAccessAllowedAce(otherAcl,ACL_REVISION,FILE_DELETE_CHILD,broadSid.data()) &&
                SetSecurityInfo(update.get(),SE_FILE_OBJECT,DACL_SECURITY_INFORMATION|PROTECTED_DACL_SECURITY_INFORMATION,
                                nullptr,nullptr,otherAcl,nullptr)==ERROR_SUCCESS,"set ACL on own synthetic contrast");
        update.reset();
        require(!pair::Writer::begin(std::move(*lease),L"take",48000) && fs::is_empty(changed),
                "stale earlier ACL observation allowed creation");
    }
    {
        Temp t;
        const auto root=makeRoot(t,L"late-collision",test.sid);
        auto owner=bindExact(root);
        require(bool(owner),"bind private fixture root");
        auto out=writer(*owner);
        require(out && fs::create_directory(root/L"take"),"late existing final setup");
        {std::ofstream marker(root/L"take"/L"original");marker<<"intact";require(bool(marker),"collision marker");}
        vg::StemTake take(root/L"take",config(),{},out);
        submit(take);
        require(take.finish(position+1).status!=Status::published && stageIn(root).empty() &&
                read(root/L"take"/L"original")=="intact" && !fs::exists(root/L"take"/L"raw.wav"),"late collision touched original");
    }
    {
        Temp t;
        const auto root=makeRoot(t,L"successful-rename-missing-readback",test.sid);
        auto owner=bindExact(root);
        auto proof=std::make_shared<receipt::Witness>();
        require(owner && proof->read().outcome==receipt::Outcome::unobserved,"fresh one-shot witness");
        auto out=writer(*owner,L"take",proof);
        require(out && proof->read().outcome==receipt::Outcome::unobserved,"staging is not publication");
        out->failPostRenameReadbackForTest();
        {
            vg::StemTake take(root/L"take",config(),{},out);
            submit(take);
            require(take.finish(position+1).status==Status::publishFailed &&
                    proof->read().outcome==receipt::Outcome::admittedUnverified && !proof->read().frames,
                    "successful rename with missing readback is unknown, never a negative receipt");
        }
        owner->revoke();
        require(out->publishPair(1)!=Status::published,"unknown receipt can't authorize blind retry");
        out.reset();owner.reset();
        require(proof->read().outcome==receipt::Outcome::admittedUnverified && stageIn(root).empty(),
                "cleanup and late veto do not downgrade an admitted unknown");
        verifyData(root/L"take"); // confirms the fixture induced actual success, not a fake kernel return
        const auto other=makeRoot(t,L"no-witness-reuse",test.sid);
        auto rejected=bindExact(other);
        require(rejected && !writer(*rejected,L"other",proof) && fs::is_empty(other) &&
                proof->read().outcome==receipt::Outcome::admittedUnverified,
                "another native writer cannot attach or clear the first attempt's witness");
    }
    std::cout<<"PASS real NTFS rename retained both WAVs when post-commit evidence was unknown\n";
    {
        Temp t;
        const auto root=makeRoot(t,L"write-fault",test.sid);
        auto owner=bindExact(root);
        require(bool(owner),"bind private fixture root");
        auto out=writer(*owner);
        require(bool(out),"short write candidate");
        out->shortenNextWetWriteForTest();
        vg::StemTake take(root/L"take",config(),{},out);
        submit(take);
        require(take.finish(position+1).status==Status::writeFailed && fs::is_empty(root),"short wet write published or left stage");
    }
    {
        Temp t;
        const auto root=makeRoot(t,L"cancel-after-drain",test.sid);
        auto owner=bindExact(root);
        require(bool(owner),"bind private fixture root");
        auto out=writer(*owner);
        require(bool(out),"revocation test candidate");
        vg::StemTake take(root/L"take",config(),{},out);
        submit(take);
        require(take.drain()==Status::capturing && !stageIn(root).empty(),"both synthetic lanes drained");
        owner->revoke();
        require(take.finish(position+1).status!=Status::published && fs::is_empty(root),"revoked take published or left stage");
    }
    {
        Temp t;
        const auto root=makeRoot(t,L"extra-stage-entry",test.sid);
        auto owner=bindExact(root);
        require(bool(owner),"bind private fixture root");
        auto out=writer(*owner);
        require(bool(out) && !stageIn(root).empty(),"stage with unrelated sibling fixture");
        const auto marker=stageIn(root)/L"unrelated";
        {std::ofstream note(marker);note<<"keep";require(bool(note),"unrelated marker setup");}
        vg::StemTake take(root/L"take",config(),{},out);
        submit(take);
        require(take.finish(position+1).status!=Status::published && read(marker)=="keep" &&
                !fs::exists(marker.parent_path()/L"raw.wav") && !fs::exists(marker.parent_path()/L"wet.wav") &&
                !fs::exists(root/L"take"),"unknown child was published or removed");
    }
    {
        Temp t;
        const auto root=makeRoot(t,L"expiry",test.sid);
        auto owner=bindExact(root);
        const auto otherRoot=makeRoot(t,L"expiry-after-lease",test.sid);
        auto other=bindExact(otherRoot);
        require(owner && other,"expiry parent scopes");
        auto intent=owner->authorize(Owner::Action::explicitlyApprovedDevelopmentCreation,generation);
        auto otherIntent=other->authorize(Owner::Action::explicitlyApprovedDevelopmentCreation,generation);
        require(intent && otherIntent,"fresh expiry fixture intents");
        auto lease=other->take(std::move(*otherIntent),generation);
        require(lease.has_value(),"pre-existing short-lived creation lease");
        std::this_thread::sleep_for(std::chrono::milliseconds(5200));
        require(!owner->take(std::move(*intent),generation) &&
                !pair::Writer::begin(std::move(*lease),L"take",48000) &&
                fs::is_empty(root) && fs::is_empty(otherRoot),"expired intent or lease accepted");
    }
    std::cout<<"PASS shared PrintedTakeSink and real fixed NTFS: account-private scope, protected output, exact mono/stereo PCM24, "
                "one no-replace commit, external FILE_DELETE_CHILD veto, stale/expiry/revoke, short write and owned-only cleanup\n";
}
}
int main() try {run();return 0;}
catch(const std::exception& ex){std::cerr<<"FAIL "<<ex.what()<<'\n';return 1;}
