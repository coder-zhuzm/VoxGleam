#pragma once
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winternl.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace voxgleam::recording::windows_raw_stage::detail { class IntegratedDirectoryStage; }

namespace voxgleam::recording::windows_destination_identity {

// A read-only handle chain on local NTFS: one existing non-reparse
// directory per component, retained without delete sharing. It proves
// neither an earlier chooser gesture nor restricted ACLs or authority to
// create/publish a recording. There is no fallback to a cross-directory
// pathname reopen.
enum class Status { ready, unsafeName, notFixed, openFailed, reparsePoint,
                    notDirectory, volumeUnverified, notWritableNtfs, identityUnavailable, apiUnavailable };
struct FileIdentity {
    std::uint64_t volume{};
    std::array<unsigned char,16> file{};
    friend bool operator==(const FileIdentity&,const FileIdentity&)=default;
};

namespace detail {
struct Close {
    void operator()(void* h) const noexcept {(void)CloseHandle(h);}
};
using Handle=std::unique_ptr<void,Close>;
inline wchar_t upperAscii(wchar_t c) noexcept {return c>=L'a' && c<=L'z'?c-(L'a'-L'A'):c;}
inline bool sameAscii(std::wstring_view a,std::wstring_view b) noexcept {
    return a.size()==b.size() && std::equal(a.begin(),a.end(),b.begin(),[](wchar_t x,wchar_t y) {
        return upperAscii(x)==upperAscii(y);
    });
}
inline bool safeComponent(std::wstring_view part) noexcept {
    if(part.empty() || part.size()>255 || part.front()==L' ' || part.back()==L'.' || part.back()==L' ' ||
       std::any_of(part.begin(),part.end(),[](wchar_t c) {
           return c<32 || std::wstring_view(L"<>:\"/\\|?*").find(c)!=std::wstring_view::npos;
       })) return false;
    auto stem=part.substr(0,part.find(L'.'));
    while(!stem.empty() && stem.back()==L' ') stem.remove_suffix(1);
    for(auto alias:{L"CON",L"PRN",L"AUX",L"NUL",L"CONIN$",L"CONOUT$"})
        if(sameAscii(stem,alias)) return false;
    if(stem.size()==4 && (sameAscii(stem.substr(0,3),L"COM") || sameAscii(stem.substr(0,3),L"LPT")) &&
       std::wstring_view(L"123456789\u00b9\u00b2\u00b3").find(stem.back())!=std::wstring_view::npos) return false;
    return true;
}
inline bool safeName(std::wstring_view p) noexcept {
    if(p.size()<4 || p.size()>1024 || upperAscii(p[0])<L'A' || upperAscii(p[0])>L'Z' ||
       p[1]!=L':' || p[2]!=L'\\') return false; // no UNC, device namespace, drive-relative or volume root
    p.remove_prefix(3);
    for(unsigned depth=0;depth<64;++depth) {
        const auto slash=p.find(L'\\');
        if(!safeComponent(p.substr(0,slash))) return false;
        if(slash==std::wstring_view::npos) return true;
        p.remove_prefix(slash+1);
    }
    return false;
}
inline Status directoryType(HANDLE h) noexcept {
    FILE_ATTRIBUTE_TAG_INFO tag{};
    if(GetFileType(h)!=FILE_TYPE_DISK ||
       !GetFileInformationByHandleEx(h,FileAttributeTagInfo,&tag,sizeof(tag))) return Status::identityUnavailable;
    if((tag.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT) || tag.ReparseTag) return Status::reparsePoint;
    FILE_STANDARD_INFO standard{};
    if(!GetFileInformationByHandleEx(h,FileStandardInfo,&standard,sizeof(standard))) return Status::identityUnavailable;
    return (tag.FileAttributes&FILE_ATTRIBUTE_DIRECTORY) && standard.Directory && !standard.DeletePending
        ?Status::ready:Status::notDirectory;
}
inline std::optional<FileIdentity> identity(HANDLE h) noexcept {
    FILE_ID_INFO id{};
    if(!GetFileInformationByHandleEx(h,FileIdInfo,&id,sizeof(id))) return {};
    FileIdentity result{};
    result.volume=static_cast<std::uint64_t>(id.VolumeSerialNumber);
    std::copy_n(id.FileId.Identifier,result.file.size(),result.file.begin());
    if(std::all_of(result.file.begin(),result.file.end(),[](auto b){return !b;})) return {};
    return result;
}
// Obtain the volume *from the opened object*, not merely the drive letter.
// In particular, an ancestor can cross onto a different volume.
inline Status actualFixedNtfs(HANDLE h,bool expectVolumeRoot) noexcept {
    constexpr std::wstring_view prefix=L"\\\\?\\Volume{";
    constexpr std::size_t guidChars=36;
    constexpr auto close=prefix.size()+guidChars;
    std::array<wchar_t,4096> finalName{};
    const auto n=GetFinalPathNameByHandleW(h,finalName.data(),static_cast<DWORD>(finalName.size()),
                                          VOLUME_NAME_GUID|FILE_NAME_NORMALIZED);
    if(n<close+2 || (expectVolumeRoot?n!=close+2:n==close+2) || n>=finalName.size() ||
       !sameAscii(std::wstring_view(finalName.data(),prefix.size()),prefix) ||
       finalName[close]!=L'}' || finalName[close+1]!=L'\\') return Status::volumeUnverified;
    for(std::size_t i=0;i<guidChars;++i) {
        const auto c=upperAscii(finalName[prefix.size()+i]);
        if(i==8 || i==13 || i==18 || i==23) {
            if(c!=L'-') return Status::volumeUnverified;
        } else if(!(c>=L'0' && c<=L'9') && !(c>=L'A' && c<=L'F')) return Status::volumeUnverified;
    }
    finalName[close+2]=L'\0'; // volume GUID root, retaining the trailing slash
    if(GetDriveTypeW(finalName.data())!=DRIVE_FIXED) return Status::notFixed;
    std::array<wchar_t,32> filesystem{};
    DWORD flags{};
    if(!GetVolumeInformationByHandleW(h,nullptr,0,nullptr,nullptr,&flags,filesystem.data(),
                                      static_cast<DWORD>(filesystem.size()))) return Status::volumeUnverified;
    const std::wstring_view name(filesystem.data());
    return sameAscii(name,L"NTFS") && !(flags&FILE_READ_ONLY_VOLUME)
        ?Status::ready:Status::notWritableNtfs;
}

// Microsoft documents RootDirectory-relative NtCreateFile and bypassing
// ordinary reparse processing at FILE_OPEN_REPARSE_POINT:
// https://learn.microsoft.com/windows/win32/api/winternl/nf-winternl-ntcreatefile
// Pass exactly one existing component (never a suffix); this makes each
// component final for that call. The opened object must then be inspected.
// No reliance on OBJ_DONT_REPARSE or undocumented flag combinations.
using NtOpen=NTSTATUS (NTAPI*)(PHANDLE,ACCESS_MASK,POBJECT_ATTRIBUTES,PIO_STATUS_BLOCK,
                              PLARGE_INTEGER,ULONG,ULONG,ULONG,ULONG,PVOID,ULONG);
inline constexpr ACCESS_MASK readDirectory=FILE_LIST_DIRECTORY|FILE_READ_ATTRIBUTES|SYNCHRONIZE;
inline constexpr ULONG sharing=FILE_SHARE_READ|FILE_SHARE_WRITE; // no rename/delete while held
inline Handle openChild(NtOpen fn,HANDLE verifiedParent,std::wstring_view leaf,
                        ACCESS_MASK requested=readDirectory,NTSTATUS* result=nullptr) noexcept {
    if(result) *result=0;
    if(!fn || !verifiedParent || !safeComponent(leaf)) return {};
    constexpr ULONG openExistingDisposition=1, synchronousNonAlert=0x20, openReparsePoint=0x200000;
    constexpr ULONG caseInsensitive=0x40; // OBJ_CASE_INSENSITIVE
    const auto bytes=static_cast<USHORT>(leaf.size()*sizeof(wchar_t));
    UNICODE_STRING name{bytes,bytes,const_cast<PWSTR>(leaf.data())};
    OBJECT_ATTRIBUTES object{};
    object.Length=sizeof(object);
    object.RootDirectory=verifiedParent;
    object.ObjectName=&name;
    object.Attributes=caseInsensitive;
    IO_STATUS_BLOCK io{};
    HANDLE opened{};
    const auto status=fn(&opened,requested,&object,&io,nullptr,0,sharing,
                         openExistingDisposition,synchronousNonAlert|openReparsePoint,nullptr,0);
    if(result) *result=status;
    Handle owned(opened==INVALID_HANDLE_VALUE?nullptr:opened);
    if(status!=0 || !owned) return {};
    return owned;
}
}

class Directory;
namespace detail {
using Owner=std::shared_ptr<const bool>;
inline const Owner& currentOwner() {
    // A non-reusable owner token, not a recyclable native thread number.
    static thread_local const auto cookie=std::make_shared<const bool>(true);
    return cookie;
}
struct StagingScope {
    Owner owner;
    FileIdentity destination;
};
struct DedicatedScope {
    Owner owner;
    FileIdentity destination;
    std::uint64_t selectionEpoch{};
};
enum class DirectoryContents { emptyNow, occupied, unavailable };

// Query the already-held handle only. Each scan restarts its private query
// cursor. This reads only directory-entry metadata, skips "." and ".." and
// stops at any other child (including reparse, hidden and system objects).
// It neither follows children nor promises a snapshot or future emptiness.
// https://learn.microsoft.com/windows/win32/api/winbase/ns-winbase-file_id_both_dir_info
inline DirectoryContents contents(HANDLE original) noexcept {
    constexpr auto nameOffset=offsetof(FILE_ID_BOTH_DIR_INFO,FileName);
    constexpr auto lengthOffset=offsetof(FILE_ID_BOTH_DIR_INFO,FileNameLength);
    constexpr auto nextOffset=offsetof(FILE_ID_BOTH_DIR_INFO,NextEntryOffset);
    // A page is more than sufficient for the only possible ignorable names;
    // bounded continuation avoids an unending scan on ambiguous responses.
    for(unsigned page=0;page<4;++page) {
        alignas(8) std::array<std::byte,4096> buffer{};
        const auto info=page?FileIdBothDirectoryInfo:FileIdBothDirectoryRestartInfo;
        if(!GetFileInformationByHandleEx(original,info,buffer.data(),static_cast<DWORD>(buffer.size())))
            return GetLastError()==ERROR_NO_MORE_FILES?DirectoryContents::emptyNow:DirectoryContents::unavailable;
        for(std::size_t position=0;position<buffer.size();) {
            const auto remain=buffer.size()-position;
            if(remain<nameOffset) return DirectoryContents::unavailable;
            DWORD length{},next{};
            std::memcpy(&length,buffer.data()+position+lengthOffset,sizeof(length));
            std::memcpy(&next,buffer.data()+position+nextOffset,sizeof(next));
            const auto extent=next?static_cast<std::size_t>(next):remain;
            if(extent>remain || extent<nameOffset || (next && next%8) ||
               !length || length%sizeof(wchar_t) || length>extent-nameOffset)
                return DirectoryContents::unavailable;
            if(length!=sizeof(wchar_t) && length!=2*sizeof(wchar_t)) return DirectoryContents::occupied;
            wchar_t shortName[2]{};
            std::memcpy(shortName,buffer.data()+position+nameOffset,length);
            if(shortName[0]!=L'.' || (length==2*sizeof(wchar_t) && shortName[1]!=L'.'))
                return DirectoryContents::occupied;
            if(!next) break;
            position+=next;
            if(position==buffer.size()) return DirectoryContents::unavailable;
        }
    }
    return DirectoryContents::unavailable;
}
}

// Internal placeholder for a separately verified owner action. This value
// alone proves neither a UI click, Windows permission, ACL nor chooser scope.
// No product UI/recorder is allowed to derive authority from it here.
enum class StagingApproval { none, ownerConfirmed };
enum class StagingStatus { ready, stale, accessDenied, unavailable };

class StagingIntent final {
public:
    StagingIntent(StagingIntent&&) noexcept=default;
    StagingIntent& operator=(StagingIntent&&) noexcept=default;
    StagingIntent(const StagingIntent&)=delete;
    StagingIntent& operator=(const StagingIntent&)=delete;
private:
    friend class Directory;
    explicit StagingIntent(std::shared_ptr<const detail::StagingScope> scope) noexcept:scope_(std::move(scope)) {}
    std::shared_ptr<const detail::StagingScope> scope_;
};

class StagingLease final {
public:
    StagingLease(StagingLease&&) noexcept=default;
    StagingLease& operator=(StagingLease&&) noexcept=default;
    StagingLease(const StagingLease&)=delete;
    StagingLease& operator=(const StagingLease&)=delete;
private:
    friend class Directory;
    friend class ::voxgleam::recording::windows_raw_stage::detail::IntegratedDirectoryStage;
    StagingLease(detail::Handle h,std::shared_ptr<const detail::StagingScope> scope) noexcept
        :handle_(std::move(h)),scope_(std::move(scope)) {}
    detail::Handle handle_; // deliberately no raw handle, duplication or file-creation surface
    std::shared_ptr<const detail::StagingScope> scope_;
};
struct StagingOpen {
    StagingStatus status{StagingStatus::stale};
    std::optional<StagingLease> lease;
};

// An internal opt-in observation after an explicit choice of a pre-existing
// dedicated folder. The choice marker is not operating-system permission,
// proof of a user ceremony, or authorization to start recording.
enum class DedicatedChoice { none, ownerConfirmed };
enum class DedicatedStatus { notReviewed, emptyNow, occupied, unavailable, stale };
class EmptyFolderReceipt final {
public:
    EmptyFolderReceipt(EmptyFolderReceipt&&) noexcept=default;
    EmptyFolderReceipt& operator=(EmptyFolderReceipt&&) noexcept=default;
    EmptyFolderReceipt(const EmptyFolderReceipt&)=delete;
    EmptyFolderReceipt& operator=(const EmptyFolderReceipt&)=delete;
private:
    friend class Directory;
    explicit EmptyFolderReceipt(std::shared_ptr<const detail::DedicatedScope> scope) noexcept
        :scope_(std::move(scope)) {}
    std::shared_ptr<const detail::DedicatedScope> scope_;
};
struct DedicatedReview {
    DedicatedStatus status{DedicatedStatus::notReviewed};
    std::optional<EmptyFolderReceipt> receipt;
};

enum class ReadScope { metadata, securityDescriptor };
struct OpenResult;
class Directory final {
public:
    Directory(Directory&&) noexcept=default;
    Directory& operator=(Directory&&) noexcept=default;
    Directory(const Directory&)=delete;
    Directory& operator=(const Directory&)=delete;

    // Checks the retained handle chain and final ID, not the old DOS name.
    [[nodiscard]] std::optional<FileIdentity> current() const noexcept {
        if(chain_.empty()) return {};
        for(const auto& opened:chain_)
            if(!opened || detail::directoryType(opened.get())!=Status::ready) return {};
        const auto now=detail::identity(chain_.back().get());
        return now==id_?now:std::nullopt;
    }
    // Use on the serialized owner only. No write-capable handle is opened
    // by observing the directory, fetching its ID, or making an intent.
    [[nodiscard]] std::optional<StagingIntent> approveStaging(StagingApproval approval) noexcept try {
        if(approval!=StagingApproval::ownerConfirmed || !current()) return {};
        staging_=std::make_shared<const detail::StagingScope>(detail::StagingScope{detail::currentOwner(),id_});
        return StagingIntent(staging_);
    } catch(...) {return {};}

    // Consume once on the same owner that received the explicit action. The
    // DOS pathname was not saved and cannot be used to reopen the directory.
    [[nodiscard]] StagingOpen openStaging(StagingIntent&& intent) noexcept try {
        const auto authorized=std::exchange(intent.scope_,{});
        if(!matches(authorized)) return {};
        if(chain_.size()<2 || !current()) {revokeStaging(); return {};}
        NTSTATUS native{};
        auto upgraded=detail::openChild(open_,chain_[chain_.size()-2].get(),leaf_,
                                         detail::readDirectory|FILE_ADD_FILE,&native);
        if(!upgraded) {
            revokeStaging();
            return {static_cast<std::uint32_t>(native)==0xc0000022u?
                         StagingStatus::accessDenied:StagingStatus::unavailable,{}};
        }
        if(!checked(upgraded.get())) {revokeStaging(); return {};}
        return {StagingStatus::ready,StagingLease(std::move(upgraded),authorized)};
    } catch(...) {return {};}

    // A receipt, not a writer authorization. The opaque upgraded lease must
    // stay with the caller. Revocation blocks future checked uses, never
    // claims to recall a foreign/duplicated HANDLE; this API exposes none.
    [[nodiscard]] std::optional<FileIdentity> stagingIdentity(const StagingLease& lease) const noexcept try {
        if(!matches(lease.scope_) || !lease.handle_ || !checked(lease.handle_.get())) return {};
        return id_;
    } catch(...) {return {};}
    void revokeStaging() noexcept {staging_.reset();}

    // Inspect on the serialized owner only. A replacement review, even if
    // it fails, makes the previous observation unusable.
    [[nodiscard]] DedicatedReview reviewDedicatedFolder(DedicatedChoice choice,
                                                         std::uint64_t selectionEpoch) noexcept try {
        invalidateDedicatedReview();
        if(choice!=DedicatedChoice::ownerConfirmed || !selectionEpoch) return {};
        if(!current()) return {DedicatedStatus::stale,{}};
        const auto observed=detail::contents(chain_.back().get());
        if(!current()) return {DedicatedStatus::stale,{}};
        if(observed==detail::DirectoryContents::occupied) return {DedicatedStatus::occupied,{}};
        if(observed!=detail::DirectoryContents::emptyNow) return {DedicatedStatus::unavailable,{}};
        dedicated_=std::make_shared<const detail::DedicatedScope>(
            detail::DedicatedScope{detail::currentOwner(),id_,selectionEpoch});
        return {DedicatedStatus::emptyNow,EmptyFolderReceipt(dedicated_)};
    } catch(...) {return {DedicatedStatus::unavailable,{}};}

    // Same reviewed selection and epoch, NOT "still empty". Independent
    // create-new and final no-replace publication remain required.
    [[nodiscard]] bool sameReviewedSelection(const EmptyFolderReceipt& receipt,
                                             std::uint64_t epoch) const noexcept try {
        const auto& scope=receipt.scope_;
        return scope && scope==dedicated_ && scope->owner==detail::currentOwner() &&
               scope->selectionEpoch==epoch && current()==scope->destination;
    } catch(...) {return false;}
    void invalidateDedicatedReview() noexcept {dedicated_.reset();}

private:
    friend OpenResult openExisting(std::wstring_view,ReadScope) noexcept;
    friend class ReadOnlyFolderReview;
    friend class WindowsPairDevelopmentOwner;
    Directory(std::vector<detail::Handle> h,FileIdentity id,detail::NtOpen open,std::wstring leaf) noexcept
        :chain_(std::move(h)),id_(id),open_(open),leaf_(std::move(leaf)) {}
    [[nodiscard]] bool matches(const std::shared_ptr<const detail::StagingScope>& scope) const {
        return scope && staging_ && scope==staging_ && scope->owner==detail::currentOwner() &&
               scope->destination==id_;
    }
    [[nodiscard]] bool checked(HANDLE h) const noexcept {
        return current() && detail::directoryType(h)==Status::ready &&
               detail::identity(h)==id_ && current().has_value();
    }
    std::vector<detail::Handle> chain_;
    FileIdentity id_;
    detail::NtOpen open_{};
    std::wstring leaf_;
    std::shared_ptr<const detail::StagingScope> staging_;
    std::shared_ptr<const detail::DedicatedScope> dedicated_;
};
struct OpenResult {
    Status status{Status::openFailed};
    std::optional<Directory> directory;
};

[[nodiscard]] inline OpenResult openExisting(std::wstring_view name,
                                             ReadScope scope=ReadScope::metadata) noexcept try {
    if(!detail::safeName(name)) return {Status::unsafeName,{}};
    const wchar_t driveRoot[]{name[0],L':',L'\\',L'\0'};
    if(GetDriveTypeW(driveRoot)!=DRIVE_FIXED) return {Status::notFixed,{}};
    const auto native=GetModuleHandleW(L"ntdll.dll");
    if(!native) return {Status::apiUnavailable,{}};
    // Convert only this SDK-documented function and never load a DLL from a
    // path, switch to a Win32 pathname walk, or follow a reparse on failure.
    const auto entry=GetProcAddress(native,"NtCreateFile");
    if(!entry) return {Status::apiUnavailable,{}};
    const auto open=reinterpret_cast<detail::NtOpen>(entry);
    const wchar_t extendedRoot[]{L'\\',L'\\',L'?',L'\\',name[0],L':',L'\\',L'\0'};
    const HANDLE raw=CreateFileW(extendedRoot,detail::readDirectory,detail::sharing,
                                nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,
                                nullptr);
    if(raw==INVALID_HANDLE_VALUE) return {Status::openFailed,{}};
    detail::Handle root(raw);
    if(const auto state=detail::directoryType(raw);state!=Status::ready) return {state,{}};
    // Reject a DOS mapping such as SUBST C:\some\folder standing in as a
    // drive root. The opened object's final name must actually be a root.
    if(const auto state=detail::actualFixedNtfs(raw,true);state!=Status::ready) return {state,{}};
    const auto rootIdentity=detail::identity(raw);
    if(!rootIdentity) return {Status::identityUnavailable,{}};
    std::vector<detail::Handle> chain;
    chain.reserve(1+static_cast<std::size_t>(std::count(name.begin(),name.end(),L'\\')));
    chain.push_back(std::move(root));
    auto final=*rootIdentity;
    std::wstring finalComponent(name.substr(name.rfind(L'\\')+1));
    name.remove_prefix(3);
    for(;;) {
        const auto slash=name.find(L'\\');
        const auto parent=chain.back().get();
        if(const auto state=detail::directoryType(parent);state!=Status::ready) return {state,{}};
        // Metadata/identity walk for all ancestors as before. READ_CONTROL
        // is read-only and requested on the final component only for an
        // explicit security observation. There is no downgrade/path reopen.
        const ACCESS_MASK access=detail::readDirectory |
            (slash==std::wstring_view::npos && scope==ReadScope::securityDescriptor?READ_CONTROL:0u);
        auto entryHandle=detail::openChild(open,parent,name.substr(0,slash),access);
        if(!entryHandle) return {Status::openFailed,{}};
        if(const auto state=detail::directoryType(entryHandle.get());state!=Status::ready) return {state,{}};
        const auto id=detail::identity(entryHandle.get());
        if(!id || id->volume!=rootIdentity->volume) return {Status::identityUnavailable,{}};
        final=*id;
        chain.push_back(std::move(entryHandle));
        if(slash==std::wstring_view::npos) break;
        name.remove_prefix(slash+1);
    }
    if(const auto state=detail::actualFixedNtfs(chain.back().get(),false);state!=Status::ready) return {state,{}};
    Directory observed(std::move(chain),final,open,std::move(finalComponent));
    if(!observed.current()) return {Status::identityUnavailable,{}};
    return {Status::ready,std::move(observed)};
} catch(...) {return {Status::openFailed,{}};}
}
#endif
