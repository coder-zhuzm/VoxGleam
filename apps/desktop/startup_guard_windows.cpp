#include "apps/desktop/startup_guard.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>

#include <array>
#include <cstddef>
#include <cstring>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace voxgleam::desktop::singleton {
namespace {
class Handle final {
public:
    explicit Handle(HANDLE value=nullptr) noexcept:value_(value) {}
    ~Handle() { reset(); }
    Handle(const Handle&)=delete;
    Handle& operator=(const Handle&)=delete;
    Handle(Handle&& other) noexcept:value_(std::exchange(other.value_,nullptr)) {}
    Handle& operator=(Handle&& other) noexcept {
        if (this!=&other) { reset(); value_=std::exchange(other.value_,nullptr); }
        return *this;
    }
    explicit operator bool() const noexcept { return value_ && value_!=INVALID_HANDLE_VALUE; }
    HANDLE get() const noexcept { return value_; }
private:
    void reset() noexcept { if (*this) ::CloseHandle(value_); }
    HANDLE value_{};
};
struct Local final {
    explicit Local(HLOCAL value) noexcept:value(value) {}
    ~Local() { if (value) ::LocalFree(value); }
    Local(const Local&)=delete;
    Local& operator=(const Local&)=delete;
    HLOCAL value;
};

struct Sid {
    alignas(SID) std::array<BYTE,SECURITY_MAX_SID_SIZE> bytes{};
    PSID get() const noexcept { return const_cast<BYTE*>(bytes.data()); }
    bool copy(PSID source) noexcept {
        return source && ::IsValidSid(source) && ::CopySid(static_cast<DWORD>(bytes.size()),get(),source);
    }
    bool equals(const Sid& other) const noexcept { return ::EqualSid(get(),other.get())!=FALSE; }
    std::optional<std::wstring> canonical() const {
        LPWSTR value{};
        if (!::ConvertSidToStringSidW(get(),&value)) return {};
        const Local free(value);
        return std::wstring(value);
    }
};
struct Identity {
    Sid user,logon,integrity;
    DWORD session{},elevated{};
    bool samePrincipal(const Identity& rhs) const noexcept {
        return session==rhs.session && user.equals(rhs.user) && logon.equals(rhs.logon);
    }
    bool sameTrust(const Identity& rhs) const noexcept {
        return samePrincipal(rhs) && elevated==rhs.elevated && integrity.equals(rhs.integrity);
    }
};

template<class T, class F>
bool readToken(HANDLE token,TOKEN_INFORMATION_CLASS type,F&& consume) {
    // These specific token info classes return one SID or a fixed structure.
    // The group result must contain just the single Logon SID.
    alignas(std::max_align_t) std::array<BYTE,256> data{};
    DWORD used{};
    return ::GetTokenInformation(token,type,data.data(),static_cast<DWORD>(data.size()),&used) &&
        used>=sizeof(T) && used<=data.size() && consume(*reinterpret_cast<const T*>(data.data()));
}

std::optional<Identity> identify(HANDLE process,DWORD pid) {
    HANDLE raw{};
    if (!::OpenProcessToken(process,TOKEN_QUERY,&raw)) return {};
    const Handle token(raw);
    Identity result;
    DWORD wts{};
    if (!::ProcessIdToSessionId(pid,&wts) ||
        !readToken<TOKEN_USER>(token.get(),TokenUser,[&](const auto& info) {
            return result.user.copy(info.User.Sid);
        }) ||
        !readToken<TOKEN_GROUPS>(token.get(),TokenLogonSid,[&](const auto& info) {
            if (info.GroupCount!=1) return false;
            const auto& group=info.Groups[0];
            return (group.Attributes&SE_GROUP_LOGON_ID)==SE_GROUP_LOGON_ID &&
                (group.Attributes&SE_GROUP_ENABLED) && !(group.Attributes&SE_GROUP_USE_FOR_DENY_ONLY) &&
                result.logon.copy(group.Sid);
        }) ||
        !readToken<TOKEN_MANDATORY_LABEL>(token.get(),TokenIntegrityLevel,[&](const auto& info) {
            return result.integrity.copy(info.Label.Sid);
        }) ||
        !readToken<DWORD>(token.get(),TokenSessionId,[&](DWORD id) {
            result.session=id;
            return id==wts;
        }) ||
        !readToken<TOKEN_ELEVATION>(token.get(),TokenElevation,[&](const auto& info) {
            result.elevated=info.TokenIsElevated;
            return true;
        })) return {};
    return result;
}

bool notImpersonating() noexcept {
    HANDLE raw{};
    if (::OpenThreadToken(::GetCurrentThread(),TOKEN_QUERY,TRUE,&raw)) {
        const Handle token(raw);
        return false;
    }
    return ::GetLastError()==ERROR_NO_TOKEN;
}

struct ScopeRule {
    std::wstring_view suffix,title;
};
constexpr std::optional<ScopeRule> rule(Scope scope) noexcept {
    switch (scope) {
        case Scope::production: return ScopeRule{L"Production",L"VoxGleam"};
        case Scope::audioLab:   return ScopeRule{L"AudioLab",L"VoxGleam Audio Lab"};
    }
    return {};
}
static_assert(rule(Scope::production)->suffix!=rule(Scope::audioLab)->suffix);
static_assert(rule(Scope::production)->title!=rule(Scope::audioLab)->title);

std::optional<std::wstring> objectName(const Identity& self,ScopeRule selected) {
    const auto user=self.user.canonical(),logon=self.logon.canonical();
    if (!user || !logon) return {};
    auto name=L"Local\\VoxGleam.Workbench.872890B3.v1."+std::wstring(selected.suffix)+L"."+
        std::to_wstring(self.session)+L"."+*user+L"."+*logon;
    if (name.size()>=MAX_PATH) return {};
    return name;
}

// Only the logon token can get the rights needed for admission. The
// OWNER RIGHTS entry suppresses implicit WRITE_DAC for the object's owner.
constexpr DWORD claimAccess=READ_CONTROL|SYNCHRONIZE;
constexpr DWORD ownerAccess=READ_CONTROL;
struct MutexSecurity {
    Sid ownerRights;
    SECURITY_DESCRIPTOR descriptor{};
    alignas(ACL) std::array<BYTE,sizeof(ACL)+2*(sizeof(ACCESS_ALLOWED_ACE)+SECURITY_MAX_SID_SIZE)> acl{};
    SECURITY_ATTRIBUTES attributes{};

    bool prepare(const Identity& self) noexcept {
        DWORD size=static_cast<DWORD>(ownerRights.bytes.size());
        auto* dacl=reinterpret_cast<ACL*>(acl.data());
        if (!::CreateWellKnownSid(WinCreatorOwnerRightsSid,nullptr,ownerRights.get(),&size) ||
            !::InitializeAcl(dacl,static_cast<DWORD>(acl.size()),ACL_REVISION) ||
            !::AddAccessAllowedAce(dacl,ACL_REVISION,claimAccess,self.logon.get()) ||
            !::AddAccessAllowedAce(dacl,ACL_REVISION,ownerAccess,ownerRights.get()) ||
            !::InitializeSecurityDescriptor(&descriptor,SECURITY_DESCRIPTOR_REVISION) ||
            !::SetSecurityDescriptorOwner(&descriptor,self.user.get(),FALSE) ||
            !::SetSecurityDescriptorDacl(&descriptor,TRUE,dacl,FALSE) ||
            !::SetSecurityDescriptorControl(&descriptor,SE_DACL_PROTECTED,SE_DACL_PROTECTED)) return false;
        attributes={static_cast<DWORD>(sizeof(SECURITY_ATTRIBUTES)),&descriptor,FALSE};
        return true;
    }

    bool exact(HANDLE handle,const Identity& self) const noexcept {
        PSID owner{};
        PACL dacl{};
        PSECURITY_DESCRIPTOR received{};
        if (::GetSecurityInfo(handle,SE_KERNEL_OBJECT,OWNER_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION,
                              &owner,nullptr,&dacl,nullptr,&received)!=ERROR_SUCCESS) return false;
        const Local free(received);
        SECURITY_DESCRIPTOR_CONTROL control{};
        DWORD rev{};
        if (!received || !::IsValidSecurityDescriptor(received) || !owner || !::IsValidSid(owner) ||
            !::EqualSid(owner,self.user.get()) || !dacl || !::IsValidAcl(dacl) || dacl->AceCount!=2 ||
            !::GetSecurityDescriptorControl(received,&control,&rev) ||
            (control&(SE_DACL_PRESENT|SE_DACL_PROTECTED))!=(SE_DACL_PRESENT|SE_DACL_PROTECTED)) return false;
        bool logonSeen=false,ownerSeen=false;
        for (DWORD i=0;i<2;++i) {
            void* raw{};
            if (!::GetAce(dacl,i,&raw)) return false;
            const auto* header=static_cast<const ACE_HEADER*>(raw);
            constexpr auto start=offsetof(ACCESS_ALLOWED_ACE,SidStart);
            if (!header || header->AceType!=ACCESS_ALLOWED_ACE_TYPE || header->AceFlags!=0 ||
                header->AceSize<start+8) return false;
            const auto* ace=static_cast<const ACCESS_ALLOWED_ACE*>(raw);
            auto* sid=const_cast<DWORD*>(&ace->SidStart);
            // Validate the subauthority count is bounded by the ACE before using
            // variable-length SID operations, including malformed DACL input.
            const auto sub=*(reinterpret_cast<const BYTE*>(sid)+1);
            if (start+::GetSidLengthRequired(sub)!=header->AceSize || !::IsValidSid(sid)) return false;
            if (!logonSeen && ace->Mask==claimAccess && ::EqualSid(sid,self.logon.get())) logonSeen=true;
            else if (!ownerSeen && ace->Mask==ownerAccess && ::EqualSid(sid,ownerRights.get())) ownerSeen=true;
            else return false;
        }
        return logonSeen && ownerSeen;
    }
};

bool ordinalEqual(std::wstring_view a,std::wstring_view b) noexcept {
    return !a.empty() && a.size()==b.size() && a.size()<=32768 &&
        ::CompareStringOrdinal(a.data(),static_cast<int>(a.size()),b.data(),static_cast<int>(b.size()),TRUE)==CSTR_EQUAL;
}
bool localDrivePath(std::wstring_view path) noexcept {
    if (path.size()<4 || path[1]!=L':' || path[2]!=L'\\' ||
        !((path[0]>=L'A' && path[0]<=L'Z') || (path[0]>=L'a' && path[0]<=L'z'))) return false;
    if (path.find(L':',2)!=std::wstring_view::npos) return false; // no ADS/device suffix
    const wchar_t root[]={path[0],L':',L'\\',0};
    return ::GetDriveTypeW(root)==DRIVE_FIXED;
}
std::optional<std::wstring> imagePath(HANDLE process) {
    std::wstring path(32768,L'\0');
    DWORD length=static_cast<DWORD>(path.size());
    if (!::QueryFullProcessImageNameW(process,0,path.data(),&length) || !length || length>=path.size()) return {};
    path.resize(length);
    return path;
}
struct Image {
    Handle file;
    FILE_ID_INFO id{};
    FILETIME lastWrite{};
    std::wstring finalPath;
};
std::optional<Image> pinImage(const std::wstring& path) {
    if (!localDrivePath(path)) return {};
    Image result;
    result.file=Handle(::CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ,nullptr,
                                    OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    if (!result.file || ::GetFileType(result.file.get())!=FILE_TYPE_DISK ||
        !::GetFileInformationByHandle(result.file.get(),&info) ||
        (info.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)) ||
        !::GetFileInformationByHandleEx(result.file.get(),FileIdInfo,&result.id,static_cast<DWORD>(sizeof result.id)))
        return {};
    result.lastWrite=info.ftLastWriteTime;
    result.finalPath.resize(32768);
    const auto n=::GetFinalPathNameByHandleW(result.file.get(),result.finalPath.data(),
        static_cast<DWORD>(result.finalPath.size()),FILE_NAME_NORMALIZED|VOLUME_NAME_GUID);
    if (!n || n>=result.finalPath.size()) return {};
    result.finalPath.resize(n);
    return result;
}
bool sameImage(const Image& a,const Image& b) noexcept {
    const std::array<BYTE,16> zero{};
    return a.id.VolumeSerialNumber==b.id.VolumeSerialNumber &&
        std::memcmp(a.id.FileId.Identifier,zero.data(),zero.size())!=0 &&
        std::memcmp(a.id.FileId.Identifier,b.id.FileId.Identifier,sizeof a.id.FileId.Identifier)==0 &&
        ordinalEqual(a.finalPath,b.finalPath) && ::CompareFileTime(&a.lastWrite,&b.lastWrite)==0;
}
bool imagePredatesProcess(const Image& image,HANDLE process) noexcept {
    FILETIME started{},finished{},kernel{},user{};
    return ::GetProcessTimes(process,&started,&finished,&kernel,&user) &&
        ::CompareFileTime(&image.lastWrite,&started)<=0;
}

struct Peer {
    Handle process;
    HWND window{};
    DWORD pid{},tid{};
};
bool scopeWindow(HWND window,std::wstring_view title) noexcept {
    if (!::IsWindow(window) || !::IsWindowVisible(window) || ::GetAncestor(window,GA_ROOT)!=window ||
        ::GetWindow(window,GW_OWNER)!=nullptr) return false;
    const auto style=::GetWindowLongPtrW(window,GWL_STYLE);
    if ((style&WS_CAPTION)!=WS_CAPTION || (style&WS_CHILD) || (::GetWindowLongPtrW(window,GWL_EXSTYLE)&WS_EX_TOOLWINDOW))
        return false;
    std::array<wchar_t,64> caption{};
    const auto n=::GetWindowTextW(window,caption.data(),static_cast<int>(caption.size()));
    return n>0 && static_cast<std::size_t>(n)<caption.size()-1 &&
        std::wstring_view(caption.data(),static_cast<std::size_t>(n))==title;
}

enum class Proof { other, ambiguous, verified };
struct CandidateSet {
    unsigned verified{};
    bool uncertain{};
    constexpr void observe(Proof p) noexcept {
        if (p==Proof::verified && verified<2) ++verified;
        if (p==Proof::ambiguous) uncertain=true;
    }
    constexpr bool unique() const noexcept { return verified==1 && !uncertain; }
};
constexpr bool candidatePolicy() {
    CandidateSet set;
    if (set.unique()) return false;                   // no incumbent window
    set.observe(Proof::other);
    set.observe(Proof::verified);
    if (!set.unique()) return false;                  // one exact proof, definite wrong image ignored
    auto uncertain=set; uncertain.observe(Proof::ambiguous);
    if (uncertain.unique()) return false;             // one same-title peer could not be authenticated
    set.observe(Proof::verified);
    return !set.unique();                            // even two exact windows are ambiguous
}
static_assert(candidatePolicy());

struct Search {
    const Identity& self;
    const std::wstring& path;
    const Image& image;
    ScopeRule selected;
    CandidateSet candidates;
    std::optional<Peer> peer;

    Proof check(HWND window) {
        DWORD pid{};
        const auto tid=::GetWindowThreadProcessId(window,&pid);
        if (!tid || pid==::GetCurrentProcessId() || !scopeWindow(window,selected.title)) return Proof::other;
        Handle process(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,FALSE,pid));
        if (!process || ::GetProcessId(process.get())!=pid ||
            ::WaitForSingleObject(process.get(),0)!=WAIT_TIMEOUT) return Proof::ambiguous;
        const auto loader=imagePath(process.get());
        if (!loader) return Proof::ambiguous;
        if (!ordinalEqual(*loader,path)) return Proof::other;
        const auto identity=identify(process.get(),pid);
        if (!identity) return Proof::ambiguous;
        if (!identity->sameTrust(self)) return Proof::other;
        const auto native=pinImage(*loader);
        if (!native || !sameImage(*native,image) || !imagePredatesProcess(*native,process.get()))
            return Proof::ambiguous;
        DWORD still{};
        if (::GetWindowThreadProcessId(window,&still)!=tid || still!=pid || !scopeWindow(window,selected.title))
            return Proof::ambiguous;
        if (!peer) peer.emplace(Peer{std::move(process),window,pid,tid});
        return Proof::verified;
    }
    static BOOL CALLBACK collect(HWND window,LPARAM context) noexcept {
        auto& search=*reinterpret_cast<Search*>(context);
        try {
            search.candidates.observe(search.check(window));
            // Enumeration can stop as soon as this snapshot cannot authorize activation.
            return !search.candidates.uncertain && search.candidates.verified<2;
        } catch (...) {
            search.candidates.observe(Proof::ambiguous);
            return FALSE;
        }
    }

    bool stillOwn() const {
        if (!peer || ::WaitForSingleObject(peer->process.get(),0)!=WAIT_TIMEOUT) return false;
        const auto identity=identify(peer->process.get(),peer->pid);
        const auto loader=imagePath(peer->process.get());
        if (!identity || !identity->sameTrust(self) || !loader || !ordinalEqual(*loader,path)) return false;
        DWORD pid{};
        return ::GetWindowThreadProcessId(peer->window,&pid)==peer->tid && pid==peer->pid &&
            scopeWindow(peer->window,selected.title);
    }
};

Claim nudgeExisting(const Identity& self,ScopeRule chosen) {
    const auto path=imagePath(::GetCurrentProcess());
    if (!path) return Claim::existingUnreachable;
    const auto own=pinImage(*path);
    if (!own || !imagePredatesProcess(*own,::GetCurrentProcess())) return Claim::existingUnreachable;
    Search search{self,*path,*own,chosen,{},{}};
    if (!::EnumWindows(Search::collect,reinterpret_cast<LPARAM>(&search)) ||
        !search.candidates.unique() || !search.stillOwn()) return Claim::existingUnreachable;

    const auto hwnd=search.peer->window;
    if (::IsIconic(hwnd) && search.stillOwn()) (void)::ShowWindowAsync(hwnd,SW_RESTORE);
    // No AllowSetForegroundWindow, input synthesis, thread attachment or
    // other focus-stealing workaround; Windows may deny ordinary activation.
    if (!search.stillOwn()) return Claim::existingUnreachable;
    if (::GetForegroundWindow()!=hwnd) (void)::SetForegroundWindow(hwnd);
    if (::GetForegroundWindow()==hwnd && search.stillOwn()) return Claim::existingNotified;
    if (!search.stillOwn()) return Claim::existingUnreachable;
    FLASHWINFO hint{static_cast<UINT>(sizeof(FLASHWINFO)),hwnd,FLASHW_TRAY,2,0};
    (void)::FlashWindowEx(&hint);
    // FlashWindowEx only reports the previous caption state, not whether a
    // notification was delivered. Do not misreport it as foreground success.
    return Claim::existingUnreachable;
}

} // namespace

struct LaunchGuard::Impl {
    std::optional<Scope> chosen;
    Claim result{Claim::unavailable};
    Handle primary;

    Claim acquire(Scope request) {
        const auto selected=rule(request);
        if (!selected || !notImpersonating()) return Claim::unavailable;
        const auto self=identify(::GetCurrentProcess(),::GetCurrentProcessId());
        if (!self) return Claim::unavailable;
        const auto name=objectName(*self,*selected);
        MutexSecurity security;
        if (!name || !security.prepare(*self)) return Claim::unavailable;

        // Existence plus the primary's held handle is the lifetime lease.
        // No initial owner/recursive ownership; the OS releases the lease
        // even after a crash. A concurrent startup/exit can be unreachable.
        ::SetLastError(ERROR_SUCCESS);
        const auto raw=::CreateMutexExW(&security.attributes,name->c_str(),0,claimAccess);
        const auto error=::GetLastError();
        Handle lease(raw);
        if (!lease || (error!=ERROR_SUCCESS && error!=ERROR_ALREADY_EXISTS) ||
            !security.exact(lease.get(),*self)) return Claim::unavailable;
        if (error==ERROR_ALREADY_EXISTS) {
            try { return nudgeExisting(*self,*selected); }
            catch (...) { return Claim::existingUnreachable; }
        }
        primary=std::move(lease);
        return Claim::primary;
    }
};
LaunchGuard::LaunchGuard() : impl_(new (std::nothrow) Impl) {}
LaunchGuard::~LaunchGuard()=default;

Claim LaunchGuard::claim(Scope scope) noexcept {
    if (!impl_ || !rule(scope)) return Claim::unavailable;
    if (impl_->chosen) return *impl_->chosen==scope ? impl_->result : Claim::unavailable;
    impl_->chosen=scope;
    try {
        impl_->result=impl_->acquire(scope);
    } catch (...) {
        // Nothing was activated without positive proof; unknown allocation
        // or OS failures cannot grant primary or fall back to an open launch.
    }
    return impl_->result;
}

} // namespace voxgleam::desktop::singleton
