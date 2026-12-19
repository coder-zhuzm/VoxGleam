#pragma once
#include "core/recording/windows_destination_identity.hpp"
#include <aclapi.h>

namespace voxgleam::recording::windows_folder_acl_observation {
namespace id=voxgleam::recording::windows_destination_identity;
enum class Shape {
    ownerOnlyTestShape, broad, inheritedOrUnprotected, unsupported,
    unavailable, staleObject, notPlainFixedNtfs, inheritableHandle
};
struct Observation {Shape shape{Shape::unavailable};bool inheritedAce{};};
struct FreeLocal {
    void operator()(void* p) const noexcept {if(p) (void)LocalFree(p);}
};

inline Observation classify(PSECURITY_DESCRIPTOR sd,PSID expectedOwner) noexcept {
    SECURITY_DESCRIPTOR_CONTROL controls{};
    DWORD revision{};
    PSID owner{};
    BOOL ownerDefaulted{},present{},daclDefaulted{};
    PACL dacl{};
    if(!sd || !IsValidSecurityDescriptor(sd) || !expectedOwner || !IsValidSid(expectedOwner) ||
       !GetSecurityDescriptorControl(sd,&controls,&revision) ||
       !GetSecurityDescriptorOwner(sd,&owner,&ownerDefaulted) || !owner || !IsValidSid(owner) ||
       !GetSecurityDescriptorDacl(sd,&present,&dacl,&daclDefaulted)) return {};
    if(!present || !dacl) return {Shape::broad,false}; // absent/null, not an empty DACL
    ACL_SIZE_INFORMATION size{};
    if(!IsValidAcl(dacl) || !GetAclInformation(dacl,&size,sizeof(size),AclSizeInformation) ||
       size.AclBytesInUse<sizeof(ACL) || size.AclBytesInUse>dacl->AclSize) return {};
    if(size.AceCount>64) return {Shape::unsupported,false};
    bool inherited=false,extraAllowed=false;
    bool exact=size.AceCount==1 && EqualSid(owner,expectedOwner) &&
        !ownerDefaulted && !daclDefaulted && dacl->AclRevision==ACL_REVISION;
    for(DWORD i=0;i<size.AceCount;++i) {
        void* raw{};
        if(!GetAce(dacl,i,&raw) || !raw) return {};
        const auto base=reinterpret_cast<std::uintptr_t>(dacl);
        const auto address=reinterpret_cast<std::uintptr_t>(raw);
        if(address<base || address-base>size.AclBytesInUse-sizeof(ACE_HEADER)) return {};
        const auto* ace=static_cast<const ACE_HEADER*>(raw);
        if(ace->AceSize<sizeof(ACE_HEADER) || ace->AceSize>size.AclBytesInUse-(address-base)) return {};
        inherited|=(ace->AceFlags&INHERITED_ACE)!=0;
        if(ace->AceType!=ACCESS_ALLOWED_ACE_TYPE) {exact=false;continue;}
        constexpr auto offset=offsetof(ACCESS_ALLOWED_ACE,SidStart);
        if(ace->AceSize<offset+8u) return {};
        const auto* allowed=static_cast<const ACCESS_ALLOWED_ACE*>(raw);
        auto* sid=const_cast<DWORD*>(&allowed->SidStart);
        const auto count=*(reinterpret_cast<const BYTE*>(sid)+1);
        if(offset+GetSidLengthRequired(count)!=ace->AceSize || !IsValidSid(sid)) return {};
        const bool matches=EqualSid(sid,expectedOwner)!=0;
        extraAllowed|=!matches && allowed->Mask!=0;
        if(!matches || ace->AceFlags!=0 || allowed->Mask!=FILE_ALL_ACCESS) exact=false;
    }
    if(inherited || !(controls&SE_DACL_PROTECTED)) return {Shape::inheritedOrUnprotected,inherited};
    if(extraAllowed) return {Shape::broad,false};
    return {exact?Shape::ownerOnlyTestShape:Shape::unsupported,false};
}

// The serialized caller owns this exact live READ_CONTROL handle. No path,
// setters, token operation or handle duplication. Two identity checks bind
// the opened object, not the descriptor's future contents or permissions.
inline Observation observe(HANDLE pinned,const id::FileIdentity& expected,PSID expectedOwner) noexcept {
    if(!pinned || pinned==INVALID_HANDLE_VALUE) return {};
    DWORD flags{};
    if(!GetHandleInformation(pinned,&flags)) return {};
    if(flags&HANDLE_FLAG_INHERIT) return {Shape::inheritableHandle,false};
    const auto eligible=[pinned] {
        return id::detail::directoryType(pinned)==id::Status::ready &&
               id::detail::actualFixedNtfs(pinned,false)==id::Status::ready;
    };
    if(!eligible()) return {Shape::notPlainFixedNtfs,false};
    if(id::detail::identity(pinned)!=expected) return {Shape::staleObject,false};
    PSECURITY_DESCRIPTOR snapshot{};
    const auto result=GetSecurityInfo(pinned,SE_FILE_OBJECT,OWNER_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION,
                                      nullptr,nullptr,nullptr,nullptr,&snapshot);
    const std::unique_ptr<void,FreeLocal> free(snapshot);
    if(!eligible() || id::detail::identity(pinned)!=expected) return {Shape::staleObject,false};
    return result==ERROR_SUCCESS?classify(snapshot,expectedOwner):Observation{};
}
}
