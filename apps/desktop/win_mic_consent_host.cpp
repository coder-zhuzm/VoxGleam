#include "apps/desktop/win_mic_consent_check.hpp"
#if defined(_WIN32) && defined(VOXGLEAM_WIN_MIC_CONSENT_HOST)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace desktop {
namespace {
// Re-read actual process logon identity, never a username or native device
// string. Refuse impersonation rather than mistaking it for the process user.
ConsentIdentity identity(void* raw) noexcept {
    const auto hwnd=static_cast<HWND>(raw);
    DWORD pid{};
    if (!hwnd || GetWindowThreadProcessId(hwnd,&pid)!=GetCurrentThreadId() ||
        pid!=GetCurrentProcessId() || GetAncestor(hwnd,GA_ROOT)!=hwnd || !IsWindowVisible(hwnd)) return {};
    HANDLE token{};
    if (OpenThreadToken(GetCurrentThread(),TOKEN_QUERY,TRUE,&token)) {CloseHandle(token);return {};}
    if (GetLastError()!=ERROR_NO_TOKEN || !OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token)) return {};
    TOKEN_STATISTICS info{};DWORD bytes{};
    const auto got=GetTokenInformation(token,TokenStatistics,&info,sizeof(info),&bytes);
    CloseHandle(token);
    if (!got || bytes<sizeof(info)) return {};
    const auto logon=(static_cast<consent::Id>(static_cast<DWORD>(info.AuthenticationId.HighPart))<<32) |
                       info.AuthenticationId.LowPart;
    return {pid,logon,static_cast<consent::Id>(reinterpret_cast<std::uintptr_t>(hwnd))};
}
}
ConsentHostPorts nativeConsentHostPorts() {return {identity,consent::developerPort};}
}
#endif
