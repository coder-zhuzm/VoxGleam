// Unevaluated WinRT SDK types only: no activation, subscription, check or prompt.
#include <type_traits>
#include <utility>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Security.Authorization.AppCapabilityAccess.h>

namespace mic = winrt::Windows::Security::Authorization::AppCapabilityAccess;
using Capability = mic::AppCapability;
using Status = mic::AppCapabilityAccessStatus;
using Handler = winrt::Windows::Foundation::TypedEventHandler<
    Capability, mic::AppCapabilityAccessChangedEventArgs>;
static_assert(std::is_same_v<decltype(std::declval<const Capability&>().RequestAccessAsync()),
                             winrt::Windows::Foundation::IAsyncOperation<Status>>);
static_assert(std::is_same_v<decltype(std::declval<const Capability&>().CheckAccess()), Status>);
static_assert(std::is_same_v<decltype(std::declval<const Capability&>().AccessChanged(
                                 std::declval<const Handler&>())),winrt::event_token>);
static_assert(std::is_same_v<decltype(std::declval<const Capability&>().AccessChanged(
                                 std::declval<const winrt::event_token&>())),void>);
