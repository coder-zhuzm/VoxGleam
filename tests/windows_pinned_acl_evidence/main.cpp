#include "readonly_evidence.hpp"
#include <filesystem>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>

namespace {
namespace vg=vg_windows_acl_fixture;
namespace id=vg::id;
namespace fs=std::filesystem;
using vg::Shape;
void need(bool yes,const char* why) {if(!yes) throw std::runtime_error(why);}
struct Temp {
    fs::path root;
    Temp() {
        const auto parent=fs::canonical(fs::temp_directory_path());
        std::random_device rand;
        for(unsigned i=0;i<12;++i) {
            auto p=parent/("vg-readonly-acl-"+std::to_string(rand()));
            if(fs::create_directory(p)){root=std::move(p);return;}
        }
        throw std::runtime_error("disposable fixture directory");
    }
    ~Temp(){std::error_code ignored;fs::remove_all(root,ignored);}
};
struct User final {
    User() {
        HANDLE handle{};
        need(OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&handle)!=0,"query-only token");
        const id::detail::Handle token(handle);
        DWORD length{};
        need(GetTokenInformation(token.get(),TokenUser,contents.data(),static_cast<DWORD>(contents.size()),&length)!=0,
             "current fixture account SID");
        sid=reinterpret_cast<TOKEN_USER*>(contents.data())->User.Sid;
        need(sid && IsValidSid(sid),"account SID unavailable");
    }
    User(const User&)=delete;User& operator=(const User&)=delete;
    alignas(TOKEN_USER) std::array<std::byte,sizeof(TOKEN_USER)+SECURITY_MAX_SID_SIZE> contents{};
    PSID sid{};
};

// ACL setup for brand-new disposable folders only. Not part of the observer.
void make(const fs::path& fixture,PSID user,DWORD mask,PSID extra=nullptr,DWORD flags=0) {
    SECURITY_DESCRIPTOR sd{};
    alignas(ACL) std::array<BYTE,sizeof(ACL)+2*(sizeof(ACCESS_ALLOWED_ACE)+SECURITY_MAX_SID_SIZE)> room{};
    auto* acl=reinterpret_cast<ACL*>(room.data());
    need(InitializeAcl(acl,static_cast<DWORD>(room.size()),ACL_REVISION) &&
         AddAccessAllowedAceEx(acl,ACL_REVISION,flags,mask,user) &&
         (!extra || AddAccessAllowedAce(acl,ACL_REVISION,FILE_GENERIC_READ,extra)) &&
         InitializeSecurityDescriptor(&sd,SECURITY_DESCRIPTOR_REVISION) &&
         SetSecurityDescriptorOwner(&sd,user,FALSE) &&
         SetSecurityDescriptorDacl(&sd,TRUE,acl,FALSE) &&
         SetSecurityDescriptorControl(&sd,SE_DACL_PROTECTED,SE_DACL_PROTECTED),"synthetic descriptor");
    SECURITY_ATTRIBUTES attrs{sizeof(SECURITY_ATTRIBUTES),&sd,FALSE};
    if(!CreateDirectoryW(fixture.c_str(),&attrs))
        throw std::runtime_error("create fixture failed "+std::to_string(GetLastError()));
}
id::detail::Handle pin(const fs::path& testFolder,bool readControl=true,bool inherit=false) {
    SECURITY_ATTRIBUTES attrs{sizeof(SECURITY_ATTRIBUTES),nullptr,inherit?TRUE:FALSE};
    const auto raw=CreateFileW(testFolder.c_str(),FILE_READ_ATTRIBUTES|SYNCHRONIZE|(readControl?READ_CONTROL:0u),
        FILE_SHARE_READ|FILE_SHARE_WRITE,&attrs,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_BACKUP_SEMANTICS,nullptr);
    return id::detail::Handle(raw==INVALID_HANDLE_VALUE?nullptr:raw);
}
void run() {
    Temp temp;
    const User account;
    const auto owner=account.sid;
    alignas(DWORD) std::array<BYTE,SECURITY_MAX_SID_SIZE> world{};
    DWORD size=static_cast<DWORD>(world.size());
    need(CreateWellKnownSid(WinWorldSid,nullptr,world.data(),&size)!=0,"contrasting SID");
    const auto priv=temp.root/L"protected",extra=temp.root/L"extra-reader";
    const auto uncommon=temp.root/L"unsupported-owner-mask",inheritFrom=temp.root/L"inherit-parent";
    const auto child=inheritFrom/L"real-child",moved=temp.root/L"ordinary-move";
    make(priv,owner,FILE_ALL_ACCESS);
    make(extra,owner,FILE_ALL_ACCESS,world.data());
    make(uncommon,owner,FILE_GENERIC_READ);
    make(inheritFrom,owner,FILE_ALL_ACCESS,nullptr,OBJECT_INHERIT_ACE|CONTAINER_INHERIT_ACE);
    need(fs::create_directory(child),"real child ACL inheritance");
    auto exact=pin(priv), broad=pin(extra), unsupported=pin(uncommon), inherited=pin(child);
    auto noReadControl=pin(priv,false), inheritedHandle=pin(priv,true,true);
    need(exact && broad && unsupported && inherited && noReadControl && inheritedHandle,"read-only fixture pins");
    const auto a=id::detail::identity(exact.get()),b=id::detail::identity(broad.get());
    const auto c=id::detail::identity(unsupported.get()),d=id::detail::identity(inherited.get());
    need(a && b && c && d && a!=b,"distinct NTFS FileIds");
    need(vg::observe(exact.get(),*a,owner).shape==Shape::ownerOnlyTestShape,"protected owner-only shape not observed");
    need(vg::observe(broad.get(),*b,owner).shape==Shape::broad,"extra reader not distinguished");
    need(vg::observe(unsupported.get(),*c,owner).shape==Shape::unsupported,"unsupported mask accepted");
    const auto observed=vg::observe(inherited.get(),*d,owner);
    need(observed.shape==Shape::inheritedOrUnprotected && observed.inheritedAce,"inherited ACE not detected");
    need(vg::observe(noReadControl.get(),*a,owner).shape==Shape::unavailable,"absent READ_CONTROL accepted");
    need(vg::observe(inheritedHandle.get(),*a,owner).shape==Shape::inheritableHandle,"inheritable handle accepted");
    need(vg::observe(broad.get(),*a,owner).shape==Shape::staleObject,"different object accepted for selected ID");
    need(vg::observe(nullptr,*a,owner).shape==Shape::unavailable,"unknown handle accepted");

    const auto alias=temp.root/L"reparse-view";
    if(CreateSymbolicLinkW(alias.c_str(),priv.c_str(),SYMBOLIC_LINK_FLAG_DIRECTORY|2u)) {
        auto view=pin(alias);
        need(view && vg::observe(view.get(),*a,owner).shape==Shape::notPlainFixedNtfs,"reparse handle not refused");
        std::cout<<"PASS real reparse handle refused before ACL read\n";
    } else {
        const auto error=GetLastError();
        need(error==ERROR_PRIVILEGE_NOT_HELD || error==ERROR_ACCESS_DENIED || error==ERROR_INVALID_PARAMETER,
             "unexpected synthetic symlink setup failure");
        std::cout<<"SKIP reparse case, unsupported fixture symlink "<<error<<'\n';
    }
    need(vg::observe(exact.get(),*a,owner).shape==Shape::ownerOnlyTestShape &&
         fs::is_empty(priv),"private directory or descriptor changed");
    noReadControl.reset();inheritedHandle.reset();exact.reset();
    need(MoveFileExW(priv.c_str(),moved.c_str(),0)!=0 &&
         MoveFileExW(moved.c_str(),priv.c_str(),0)!=0,"observer retained a handle");
    std::cout<<"PASS fixed NTFS: protected owner-only evidence, explicit extra reader, inherited ACE, "
                "unsupported mask, missing READ_CONTROL, inheritable handle, wrong ID and no retained pin\n";
}
}
int main() try {run();return 0;}
catch(const std::exception& ex){std::cerr<<"FAIL "<<ex.what()<<'\n';return 1;}
