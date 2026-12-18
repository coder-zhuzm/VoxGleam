#pragma once
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace voxgleam::recording::windows_destination_identity {

// A read-only observation of the exact opened NTFS directory object. This is
// not an attestation of the chooser gesture, its ancestors, restricted ACLs,
// or authority to create or publish a recording. Do not reopen by name.
enum class Status { ready, unsafeName, notFixed, openFailed, reparsePoint,
                    notDirectory, volumeUnverified, notWritableNtfs, identityUnavailable };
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
    for(;;) {
        const auto slash=p.find(L'\\');
        if(!safeComponent(p.substr(0,slash))) return false;
        if(slash==std::wstring_view::npos) return true;
        p.remove_prefix(slash+1);
    }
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
inline Status actualFixedNtfs(HANDLE h) noexcept {
    constexpr std::wstring_view prefix=L"\\\\?\\Volume{";
    constexpr std::size_t guidChars=36;
    constexpr auto close=prefix.size()+guidChars;
    std::array<wchar_t,4096> finalName{};
    const auto n=GetFinalPathNameByHandleW(h,finalName.data(),static_cast<DWORD>(finalName.size()),
                                          VOLUME_NAME_GUID|FILE_NAME_NORMALIZED);
    if(n<=close+2 || n>=finalName.size() || !sameAscii(std::wstring_view(finalName.data(),prefix.size()),prefix) ||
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
}

struct OpenResult;
class Directory final {
public:
    Directory(Directory&&) noexcept=default;
    Directory& operator=(Directory&&) noexcept=default;
    Directory(const Directory&)=delete;
    Directory& operator=(const Directory&)=delete;

    // Checks the saved ID and current final-component type on the retained
    // handle, not whether the old pathname still reaches it.
    [[nodiscard]] std::optional<FileIdentity> current() const noexcept {
        if(!handle_ || detail::directoryType(handle_.get())!=Status::ready) return {};
        const auto now=detail::identity(handle_.get());
        return now==id_?now:std::nullopt;
    }
private:
    friend OpenResult openExisting(std::wstring_view) noexcept;
    Directory(detail::Handle h,FileIdentity id) noexcept : handle_(std::move(h)),id_(id) {}
    detail::Handle handle_;
    FileIdentity id_;
};
struct OpenResult {
    Status status{Status::openFailed};
    std::optional<Directory> directory;
};

[[nodiscard]] inline OpenResult openExisting(std::wstring_view name) noexcept try {
    if(!detail::safeName(name)) return {Status::unsafeName,{}};
    const wchar_t driveRoot[]{name[0],L':',L'\\',L'\0'};
    if(GetDriveTypeW(driveRoot)!=DRIVE_FIXED) return {Status::notFixed,{}};
    std::wstring path=L"\\\\?\\";
    path.append(name);
    // Open only the final object without following its reparse point. This
    // flag is not a no-follow walk of all the intermediate components.
    const HANDLE raw=CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,
                                nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,
                                nullptr);
    if(raw==INVALID_HANDLE_VALUE) return {Status::openFailed,{}};
    detail::Handle found(raw);
    if(const auto state=detail::directoryType(raw);state!=Status::ready) return {state,{}};
    const auto before=detail::identity(raw);
    if(!before) return {Status::identityUnavailable,{}};
    if(const auto state=detail::actualFixedNtfs(raw);state!=Status::ready) return {state,{}};
    if(const auto state=detail::directoryType(raw);state!=Status::ready) return {state,{}};
    if(detail::identity(raw)!=before) return {Status::identityUnavailable,{}};
    return {Status::ready,Directory(std::move(found),*before)};
} catch(...) {return {Status::openFailed,{}};}
}
#endif
