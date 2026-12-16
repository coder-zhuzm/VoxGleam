#pragma once
#if !defined(_WIN32) || !defined(_M_X64) || defined(_M_ARM64EC)
#error "This fixed-receipt lab targets native Windows x64 MSVC only."
#endif
#include <windows.h>
#include <bcrypt.h>
#include "own-win-vst3-bundle.hpp"
#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>

namespace voxgleam::lab::win {
namespace fs=std::filesystem;
constexpr auto uidText="ABCDEF019182FAEB56674C6D56673031";
constexpr auto effectName="VoxGleam";
constexpr auto bundleName=L"VoxGleam.vst3";
constexpr auto imageRelative=L"Contents\\x86_64-win\\VoxGleam.vst3";
constexpr std::uint64_t readLimit=256ULL*1024*1024;

class Handle {
public:
    explicit Handle(HANDLE value=nullptr) noexcept:value_(value) {}
    ~Handle() { reset(); }
    Handle(const Handle&)=delete;
    Handle& operator=(const Handle&)=delete;
    Handle(Handle&& other) noexcept:value_(std::exchange(other.value_,nullptr)) {}
    Handle& operator=(Handle&& other) noexcept {
        if (&other!=this) { reset(); value_=std::exchange(other.value_,nullptr); }
        return *this;
    }
    explicit operator bool() const noexcept { return value_ && value_!=INVALID_HANDLE_VALUE; }
    HANDLE get() const noexcept { return value_; }
private:
    void reset() noexcept { if (*this) ::CloseHandle(value_); value_=nullptr; }
    HANDLE value_{};
};

inline bool nativeAmd64() noexcept {
    USHORT process{},native{};
    // In particular, reject x64 emulation on a Windows-on-ARM host.
    return ::IsWow64Process2(::GetCurrentProcess(),&process,&native) &&
        process==IMAGE_FILE_MACHINE_UNKNOWN && native==IMAGE_FILE_MACHINE_AMD64;
}

inline bool restrictProcessLoader() noexcept {
    // Only these standalone processes change their future default DLL lookup.
    // No PATH/CWD/bundle sibling fallback, system registration or app setting.
    return nativeAmd64() && ::SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
}

inline bool fixedLocalPath(const fs::path& path) {
    const auto disk=path.root_name().native();
    if (!path.is_absolute() || disk.size()!=2 || disk[1]!=L':' ||
        !((disk[0]>=L'A' && disk[0]<=L'Z') || (disk[0]>=L'a' && disk[0]<=L'z')) ||
        ::GetDriveTypeW(path.root_path().c_str())!=DRIVE_FIXED) return false;
    // No junction, symbolic link, mount reparse or device namespace.
    auto prefix=path.root_path();
    for (const auto& name:path.relative_path()) {
        if (name.empty() || name==L"." || name==L".." || name.native().find(L':')!=std::wstring::npos)
            return false;
        prefix/=name;
        const auto attrs=::GetFileAttributesW(prefix.c_str());
        if (attrs==INVALID_FILE_ATTRIBUTES || attrs&FILE_ATTRIBUTE_REPARSE_POINT) return false;
    }
    std::error_code ec;
    return fs::canonical(path,ec)==path && !ec;
}

inline Handle lockDirectory(const fs::path& path) {
    Handle h(::CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,
        nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    if (!h || !::GetFileInformationByHandle(h.get(),&info) ||
        !(info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY) ||
        info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT) return Handle{};
    return h;
}

inline bool hashMatches(HANDLE read,std::uint64_t count,std::string_view sha) {
    if (!count || count>readLimit || sha.size()!=64) return false;
    BCRYPT_ALG_HANDLE algorithm{};
    if (::BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0) return false;
    struct AlgorithmScope {
        BCRYPT_ALG_HANDLE alg;
        ~AlgorithmScope() { ::BCryptCloseAlgorithmProvider(alg,0); }
    } alg{algorithm};
    BCRYPT_HASH_HANDLE hash{};
    if (::BCryptCreateHash(alg.alg,&hash,nullptr,0,nullptr,0,0)<0) return false;
    struct HashScope {
        BCRYPT_HASH_HANDLE hash;
        ~HashScope() { ::BCryptDestroyHash(hash); }
    } digest{hash};
    std::array<UCHAR,64*1024> chunk{};
    while (count) {
        const auto wanted=static_cast<DWORD>(count<chunk.size()?count:chunk.size());
        DWORD got{};
        if (!::ReadFile(read,chunk.data(),wanted,&got,nullptr) || got!=wanted ||
            ::BCryptHashData(digest.hash,chunk.data(),got,0)<0) return false;
        count-=got;
    }
    DWORD trailing{};
    std::array<UCHAR,32> out{};
    if (!::ReadFile(read,chunk.data(),1,&trailing,nullptr) || trailing ||
        ::BCryptFinishHash(digest.hash,out.data(),static_cast<ULONG>(out.size()),0)<0) return false;
    constexpr std::string_view hex="0123456789abcdef";
    for (std::size_t i=0;i<out.size();++i)
        if (sha[2*i]!=hex[out[i]>>4] || sha[2*i+1]!=hex[out[i]&15]) return false;
    return true;
}

inline Handle lockFile(const fs::path& path,std::uint64_t count,std::string_view sha) {
    if (!fixedLocalPath(path)) return Handle{};
    Handle h(::CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    if (!h || ::GetFileType(h.get())!=FILE_TYPE_DISK || !::GetFileInformationByHandle(h.get(),&info) ||
        info.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT) ||
        info.nNumberOfLinks!=1 ||
        ((std::uint64_t(info.nFileSizeHigh)<<32)|info.nFileSizeLow)!=count ||
        !hashMatches(h.get(),count,sha)) return Handle{};
    // Keep the already verified member open: new open-for-write or delete
    // requests for this file cannot share it while JUCE uses the exact path.
    return h;
}

inline bool onlyChild(const fs::path& dir,const fs::path& expected) {
    std::error_code ec;
    fs::directory_iterator i(dir,ec),end;
    if (ec || i==end || i->path().filename()!=expected) return false;
    i.increment(ec);
    return !ec && i==end;
}

class PackageLease {
public:
    explicit PackageLease(const fs::path& path) {
        if (path!=fs::path(vgWinLabBuild::bundle) || path.filename()!=bundleName ||
            !fixedLocalPath(path)) return;
        const auto contents=path/L"Contents";
        binary_=path/imageRelative;
        // Lock the private config and artefact ancestors too. Refuse a changed
        // roster, but do not run discovery outside the three known directories.
        products_=lockDirectory(path.parent_path());
        config_=lockDirectory(path.parent_path().parent_path());
        root_=lockDirectory(path);
        contents_=lockDirectory(contents);
        arch_=lockDirectory(binary_.parent_path());
        if (!products_ || !config_ || !root_ || !contents_ || !arch_ || !roster(path)) return;
        module_=lockFile(binary_,vgWinLabBuild::binaryBytes,vgWinLabBuild::binarySha256);
        if (module_ && roster(path)) valid_=true;
    }
    explicit operator bool() const noexcept { return valid_; }
    const fs::path& binary() const noexcept { return binary_; }
private:
    bool roster(const fs::path& path) const {
        const auto contents=path/L"Contents";
        return onlyChild(path,L"Contents") && onlyChild(contents,L"x86_64-win") &&
            onlyChild(binary_.parent_path(),bundleName);
    }
    Handle products_,config_,root_,contents_,arch_,module_;
    fs::path binary_;
    bool valid_{};
};

inline bool fixedBundle(const fs::path& path) { return bool(PackageLease(path)); }

} // namespace voxgleam::lab::win
