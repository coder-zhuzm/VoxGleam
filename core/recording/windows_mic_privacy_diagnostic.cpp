#include "core/recording/windows_mic_privacy_diagnostic.hpp"
#if defined(_WIN32) && defined(VOXGLEAM_ENABLE_WINDOWS_MIC_PRIVACY_DIAGNOSTIC) && VOXGLEAM_ENABLE_WINDOWS_MIC_PRIVACY_DIAGNOSTIC
#if defined(VOXGLEAM_REQUIRE_MIC_PRIVACY_DIAGNOSTIC_SDK) && !__has_include(<windows.security.authorization.appcapabilityaccess.h>)
#error Install a Windows SDK with the AppCapability WinRT ABI header (Windows 10 SDK 18362 or later)
#endif
#if __has_include(<windows.security.authorization.appcapabilityaccess.h>)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <roapi.h>
#include <winstring.h>
#include <windows.security.authorization.appcapabilityaccess.h>
#include <memory>
namespace voxgleam::recording::windows_mic_privacy_diagnostic {
namespace {
namespace cap=ABI::Windows::Security::Authorization::AppCapabilityAccess;
static_assert(cap::AppCapabilityAccessStatus_DeniedBySystem==0 &&
              cap::AppCapabilityAccessStatus_NotDeclaredByApp==1 &&
              cap::AppCapabilityAccessStatus_DeniedByUser==2 &&
              cap::AppCapabilityAccessStatus_UserPromptRequired==3 &&
              cap::AppCapabilityAccessStatus_Allowed==4);
struct Release {void operator()(IUnknown* x) const noexcept {if (x) x->Release();}};
template<class T> using Com=std::unique_ptr<T,Release>;
struct Runtime {
    const HRESULT init=RoInitialize(RO_INIT_MULTITHREADED);
    ~Runtime(){if (SUCCEEDED(init)) RoUninitialize();}
};
struct Text {
    HSTRING value{};
    ~Text(){WindowsDeleteString(value);}
    template<std::size_t N> [[nodiscard]] HRESULT make(const wchar_t (&s)[N]) noexcept {
        return WindowsCreateString(s,static_cast<UINT32>(N-1),&value);
    }
};
[[nodiscard]] Raw unsupportedOrUnknown(HRESULT hr) noexcept {
    if (hr==REGDB_E_CLASSNOTREG || hr==E_NOINTERFACE || hr==E_NOTIMPL ||
        hr==HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED) ||
        hr==HRESULT_FROM_WIN32(APPMODEL_ERROR_NO_PACKAGE))
        return {Observation::unsupported};
    return {Observation::failed}; // E_ACCESSDENIED is not a CheckAccess enum
}
[[nodiscard]] Raw readCapability() noexcept {
    const Runtime runtime;
    if (FAILED(runtime.init)) return unsupportedOrUnknown(runtime.init);
    Text type;
    auto hr=type.make(L"Windows.Security.Authorization.AppCapabilityAccess.AppCapability");
    if (FAILED(hr)) return unsupportedOrUnknown(hr);
    void* raw{};
    hr=RoGetActivationFactory(type.value,__uuidof(cap::IAppCapabilityStatics),&raw);
    const Com<cap::IAppCapabilityStatics> api(static_cast<cap::IAppCapabilityStatics*>(raw));
    if (FAILED(hr) || !api) return unsupportedOrUnknown(FAILED(hr)?hr:E_UNEXPECTED);
    Text capability;
    hr=capability.make(L"microphone"); // app capability, never an endpoint ID
    if (FAILED(hr)) return unsupportedOrUnknown(hr);
    cap::IAppCapability* item{};
    hr=api->Create(capability.value,&item);
    const Com<cap::IAppCapability> app(item);
    if (FAILED(hr) || !app) return unsupportedOrUnknown(FAILED(hr)?hr:E_UNEXPECTED);
    // Require S_OK AND an explicitly populated, recognized status. S_OK or
    // a created WinRT object alone does not turn into Allowed.
    // 7 is an unused value within the C enum's 0..7 conversion range.
    auto status=static_cast<cap::AppCapabilityAccessStatus>(7);
    hr=app->CheckAccess(&status);
    if (hr!=S_OK) return unsupportedOrUnknown(hr);
    return {Observation::returnedEnum,static_cast<int>(status)};
}
}
Status checkNative(ExplicitCheck& action) noexcept {
    return check(action,true,[]{return readCapability();});
}
}
#else
namespace voxgleam::recording::windows_mic_privacy_diagnostic {
Status checkNative(ExplicitCheck& action) noexcept {
    return check(action,true,[]{return Raw{Observation::unsupported};});
}
}
#endif
#endif
