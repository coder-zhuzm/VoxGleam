#pragma once
#if defined(_WIN32)

#include <windows.h>
#include <bcrypt.h>
#include <winternl.h>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <span>
#include <string_view>
#include <utility>

namespace voxgleam::recording::windows_raw_stage {

enum class OptIn { disabled, isolatedFixedNtfs };
enum class Publish { saved, exists, failed };

namespace detail {
struct FixtureCommitAccess;
struct FixtureRawHandleAccess;
class IntegratedDirectoryStage;
class Handle final {
public:
    explicit Handle(HANDLE h=nullptr) noexcept : h_(h) {}
    ~Handle() {reset();}
    Handle(const Handle&)=delete;
    Handle& operator=(const Handle&)=delete;
    Handle(Handle&& other) noexcept : h_(std::exchange(other.h_,nullptr)) {}
    [[nodiscard]] HANDLE get() const noexcept {return h_;}
    explicit operator bool() const noexcept {return h_ && h_!=INVALID_HANDLE_VALUE;}
    void reset(HANDLE next=nullptr) noexcept {
        if(*this) (void)CloseHandle(h_);
        h_=next;
    }
private:
    HANDLE h_{};
};
[[nodiscard]] inline bool plainDirectory(HANDLE directory) noexcept {
    FILE_ATTRIBUTE_TAG_INFO shape{};
    FILE_STANDARD_INFO status{};
    return GetFileType(directory)==FILE_TYPE_DISK &&
        GetFileInformationByHandleEx(directory,FileAttributeTagInfo,&shape,sizeof(shape)) &&
        (shape.FileAttributes&FILE_ATTRIBUTE_DIRECTORY) &&
        !(shape.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT) && !shape.ReparseTag &&
        GetFileInformationByHandleEx(directory,FileStandardInfo,&status,sizeof(status)) &&
        status.Directory && !status.DeletePending;
}
[[nodiscard]] inline std::size_t guidRootLength(std::wstring_view path) noexcept {
    constexpr std::wstring_view prefix=L"\\\\?\\Volume{";
    constexpr auto begin=prefix.size(), end=begin+36;
    if(!path.starts_with(prefix) || path.size()<end+2 || path[end]!=L'}' || path[end+1]!=L'\\') return 0;
    for(std::size_t i=0;i<36;++i) {
        const auto c=path[begin+i];
        if(i==8 || i==13 || i==18 || i==23) {
            if(c!=L'-') return 0;
        } else if(!((c>=L'0' && c<=L'9') || (c>=L'a' && c<=L'f') || (c>=L'A' && c<=L'F'))) return 0;
    }
    return end+2;
}
[[nodiscard]] inline bool fixedNtfs(HANDLE directory) noexcept {
    if(!plainDirectory(directory)) return false;
    std::array<wchar_t,2048> observed{};
    // Observation only: the volume name is NOT reopened as a directory
    // or used to derive ANY staging, rename, or cleanup path.
    const auto n=GetFinalPathNameByHandleW(directory,observed.data(),static_cast<DWORD>(observed.size()),
                                          FILE_NAME_OPENED|VOLUME_NAME_GUID);
    if(!n || n>=observed.size()) return false;
    const auto root=guidRootLength({observed.data(),n}); // SMB has no such Mount Manager name.
    if(!root || root>=n) return false; // not an unscoped volume root
    observed[root]=L'\0';
    if(GetDriveTypeW(observed.data())!=DRIVE_FIXED) return false;
    std::array<wchar_t,16> filesystem{};
    return GetVolumeInformationByHandleW(directory,nullptr,0,nullptr,nullptr,nullptr,filesystem.data(),
                                          static_cast<DWORD>(filesystem.size())) &&
           std::wstring_view(filesystem.data())==L"NTFS";
}
using NtCreate=NTSTATUS (NTAPI*)(PHANDLE,ACCESS_MASK,POBJECT_ATTRIBUTES,PIO_STATUS_BLOCK,
                                PLARGE_INTEGER,ULONG,ULONG,ULONG,ULONG,PVOID,ULONG);
// FILE_INFORMATION_CLASS is a 32-bit NT enum; use its documented ABI.
using NtSet=NTSTATUS (NTAPI*)(HANDLE,PIO_STATUS_BLOCK,PVOID,ULONG,ULONG);
template<class F> [[nodiscard]] inline F ntFunction(const char* exportName) noexcept {
    const auto ntdll=GetModuleHandleW(L"ntdll.dll"); // already-loaded system module only
    return ntdll?std::bit_cast<F>(GetProcAddress(ntdll,exportName)):nullptr;
}
struct NativeRename {
    BOOLEAN replaceIfExists;
    HANDLE root;
    ULONG nameLength;
    WCHAR name[1];
}; // FILE_RENAME_INFORMATION (legacy FileRenameInformation, not the Ex flags)
static_assert(offsetof(NativeRename,root)==offsetof(FILE_RENAME_INFO,RootDirectory));
static_assert(offsetof(NativeRename,name)==offsetof(FILE_RENAME_INFO,FileName));
[[nodiscard]] inline bool deleteOnClose(HANDLE file) noexcept {
    FILE_DISPOSITION_INFO remove{TRUE};
    return SetFileInformationByHandle(file,FileDispositionInfo,&remove,sizeof(remove))!=0;
}
}

// The caller must already own an explicitly admitted, private take directory.
// This adapter never chooses a directory or mints permission or a chooser
// grant. The borrowed handle must remain valid during open(); an owned
// duplicate then pins that directory, and all mutations use held handles.
// Single serialized writer thread; there is no hardware or desktop caller.
class StagedFile final {
    StagedFile(HANDLE bound,detail::Handle owner,detail::Handle file) noexcept
        : directoryOwner_(std::move(owner)),directory_(bound),file_(std::move(file)) {}
public:
    ~StagedFile() { (void)abandon(); }
    StagedFile(const StagedFile&)=delete;
    StagedFile& operator=(const StagedFile&)=delete;

    // Bounded synchronous writes; short/failed writes permanently veto rename.
    [[nodiscard]] bool append(std::span<const char> bytes) noexcept {
        constexpr std::uint64_t maxRiffSize=(std::numeric_limits<std::uint32_t>::max)()+8ull;
        if(!ready() || bytes.empty() || bytes.size()>maxChunk || bytes.size()>maxRiffSize-total_ ||
           !writeExact(bytes)) return fail();
        total_+=bytes.size();
        return true;
    }
    // For a future WAV sink: repair a prefix already written, e.g. a RIFF
    // size header. This cannot extend the file or touch another directory.
    [[nodiscard]] bool rewritePrefix(std::span<const char> bytes) noexcept {
        if(!ready() || bytes.empty() || bytes.size()>maxChunk || bytes.size()>total_ ||
           !seek(0) || !writeExact(bytes) || !seek(total_)) return fail();
        return true;
    }
    // The future recording owner supplies the actual Stop/drain proof before
    // calling this *file* primitive. Neither Flush nor Rename is that proof.
    // Single shot. No fallback (not even a same-parent pathname rename).
    [[nodiscard]] Publish publish() noexcept {
        return publishAdmitted([]() noexcept {return true;});
    }

    [[nodiscard]] ULONG lastRenameStatus() const noexcept {return lastRenameStatus_;}

    // No cleanup by name. Failure is observable to the owner; never infer
    // that a failing filesystem removed an abandoned stage.
    [[nodiscard]] bool abandon() noexcept {
        failed_=true;
        if(!file_) return true;
        if(!detail::deleteOnClose(file_.get())) return false;
        file_.reset();
        return true;
    }

private:
    friend struct detail::FixtureCommitAccess;
    friend struct detail::FixtureRawHandleAccess;
    [[nodiscard]] static std::unique_ptr<StagedFile> openTemporaryInjected(HANDLE borrowed,
                                                        OptIn enabled=OptIn::disabled) noexcept {
        if(enabled!=OptIn::isolatedFixedNtfs || !borrowed || borrowed==INVALID_HANDLE_VALUE) return {};
        HANDLE same{};
        if(!DuplicateHandle(GetCurrentProcess(),borrowed,GetCurrentProcess(),&same,
                            0,FALSE,DUPLICATE_SAME_ACCESS)) return {};
        return openAdmitted(same,detail::Handle(same));
    }

    friend class detail::IntegratedDirectoryStage;
    // Standalone fixture owns a duplicate; the reviewed fixture keeps
    // its opaque typed lease alive and uses ONLY that handle as an alias.
    [[nodiscard]] static std::unique_ptr<StagedFile> openAdmitted(HANDLE bound,
                                                          detail::Handle owner=detail::Handle{}) noexcept {
        if(!detail::fixedNtfs(bound)) return {};
        const auto create=detail::ntFunction<detail::NtCreate>("NtCreateFile");
        if(!create || !detail::ntFunction<detail::NtSet>("NtSetInformationFile")) return {};
        std::array<unsigned char,16> nonce{};
        if(BCryptGenRandom(nullptr,nonce.data(),static_cast<ULONG>(nonce.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)!=0)
            return {};
        constexpr std::wstring_view prefix=L".voxgleam-raw-";
        constexpr auto length=prefix.size()+2*nonce.size();
        constexpr std::wstring_view hex=L"0123456789abcdef";
        std::array<wchar_t,length+1> name{};
        std::memcpy(name.data(),prefix.data(),prefix.size()*sizeof(wchar_t));
        for(std::size_t i=0;i<nonce.size();++i) {
            name[prefix.size()+2*i]=hex[nonce[i]>>4];
            name[prefix.size()+2*i+1]=hex[nonce[i]&15];
        }
        UNICODE_STRING leaf{static_cast<USHORT>(length*sizeof(wchar_t)),
                            static_cast<USHORT>(name.size()*sizeof(wchar_t)),name.data()};
        constexpr ULONG caseInsensitive=0x40u, dontReparse=0x1000u; // OBJECT_ATTRIBUTES
        OBJECT_ATTRIBUTES attributes{sizeof(OBJECT_ATTRIBUTES),bound,&leaf,
                                     caseInsensitive|dontReparse,nullptr,nullptr};
        constexpr ULONG newOnly=2u; // NtCreateFile: FILE_CREATE, not open or overwrite
        constexpr ULONG syncNonAlert=0x20u, nonDirectory=0x40u, openReparsePoint=0x00200000u;
        IO_STATUS_BLOCK io{};
        HANDLE result{};
        const auto status=create(&result,GENERIC_WRITE|FILE_READ_ATTRIBUTES|DELETE|SYNCHRONIZE,
             &attributes,&io,nullptr,FILE_ATTRIBUTE_NORMAL,0,newOnly,
             syncNonAlert|nonDirectory|openReparsePoint,nullptr,0);
        detail::Handle file(result);
        if(status!=0 || !file) return {}; // refuse unfamiliar status, release any returned handle
        constexpr ULONG_PTR created=2u; // IO_STATUS_BLOCK: FILE_CREATED
        if(io.Information!=created) return {}; // no write; unfamiliar disposition is not ownership
        auto* resultOwner=new(std::nothrow) StagedFile(bound,std::move(owner),std::move(file));
        if(!resultOwner && file) (void)detail::deleteOnClose(file.get());
        return std::unique_ptr<StagedFile>(resultOwner);
    }

    template<class Admission>
    [[nodiscard]] Publish publishAdmitted(Admission&& admit) noexcept {
        static_assert(noexcept(static_cast<bool>(admit())));
        if(!ready() || !total_ || !detail::plainDirectory(directory_) ||
           !FlushFileBuffers(file_.get())) { (void)fail(); return Publish::failed; }
        constexpr wchar_t name[]=L"raw.wav";
        constexpr auto offset=offsetof(detail::NativeRename,name);
        constexpr auto size=offset+sizeof(name);
        static_assert(size>=sizeof(detail::NativeRename));
        alignas(detail::NativeRename) std::byte buffer[size]{};
        auto* info=::new(static_cast<void*>(buffer)) detail::NativeRename{};
        info->replaceIfExists=FALSE;
        info->root=directory_;
        info->nameLength=sizeof(name)-sizeof(wchar_t);
        std::memcpy(buffer+offset,name,sizeof(name));
        const auto rename=detail::ntFunction<detail::NtSet>("NtSetInformationFile");
        if(!rename) { (void)fail();return Publish::failed; }
        constexpr ULONG fileRenameInformation=10u;
        constexpr ULONG objectNameCollision=0xc0000035u;
        IO_STATUS_BLOCK io{};
        // All candidate byte I/O and Flush have completed. A missed or
        // withdrawn admission may only abandon the owned staging file.
        // This decision admits one syscall, never recalls it once entered.
        if(!static_cast<bool>(admit())) { (void)abandon();return Publish::failed; }
        lastRenameStatus_=static_cast<ULONG>(rename(file_.get(),&io,buffer,static_cast<ULONG>(size),
                                                    fileRenameInformation));
        if(lastRenameStatus_!=0) {
            (void)fail();
            return lastRenameStatus_==objectNameCollision?Publish::exists:Publish::failed;
        }
        published_=true;
        file_.reset();
        return Publish::saved;
    }
    static constexpr std::size_t maxChunk=64*1024;
    bool ready() const noexcept {return file_ && !failed_ && !published_;}
    bool fail() noexcept {failed_=true;return false;}
    bool seek(std::uint64_t pos) noexcept {
        LARGE_INTEGER next{};
        next.QuadPart=static_cast<LONGLONG>(pos);
        return SetFilePointerEx(file_.get(),next,nullptr,FILE_BEGIN)!=0;
    }
    bool writeExact(std::span<const char> bytes) noexcept {
        DWORD written{};
        const auto length=static_cast<DWORD>(bytes.size());
        return WriteFile(file_.get(),bytes.data(),length,&written,nullptr) && written==length;
    }

    detail::Handle directoryOwner_; // empty only when paired with the retained DirectoryStage owner
    HANDLE directory_{};
    detail::Handle file_;
    std::uint64_t total_{};
    ULONG lastRenameStatus_{};
    bool failed_{},published_{};
};

#if (defined(VOXGLEAM_TEST_WINDOWS_RAW_STAGE) && VOXGLEAM_TEST_WINDOWS_RAW_STAGE) || \
    (defined(VOXGLEAM_TEST_WINDOWS_STAGED_RAW_SINK) && VOXGLEAM_TEST_WINDOWS_STAGED_RAW_SINK)
namespace detail {
struct FixtureRawHandleAccess final {
    [[nodiscard]] static std::unique_ptr<StagedFile> open(HANDLE fixture,
                                                        OptIn enabled=OptIn::disabled) noexcept {
        return StagedFile::openTemporaryInjected(fixture,enabled);
    }
};
}
#endif

#if defined(VOXGLEAM_TEST_WINDOWS_STAGED_RAW_SINK) && VOXGLEAM_TEST_WINDOWS_STAGED_RAW_SINK
namespace detail {
// Test composition only. The ordinary staging surface exposes no callback
// or handle loan. A real owner must scope and explicitly review its contract.
struct FixtureCommitAccess final {
    template<class Admission>
    [[nodiscard]] static Publish publish(StagedFile& file,Admission&& admit) noexcept {
        return file.publishAdmitted(std::forward<Admission>(admit));
    }
};
}
#endif

} // namespace voxgleam::recording::windows_raw_stage
#endif // _WIN32
