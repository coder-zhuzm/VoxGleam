#pragma once
#ifdef __APPLE__
namespace desktop::mac_rack_device {
// Status only. No user permission is requested by this API. A previously
// authorized app still needs its own valid bundle description and fresh
// native preflight; this is not a device-open authorization.
enum class SystemMicPermission { unknown, undetermined, denied, restricted, authorized };
struct ExistingMicStatus {
    SystemMicPermission status{SystemMicPermission::unknown};
    bool declaresMicrophoneUse{};
};
[[nodiscard]] ExistingMicStatus readExistingMicrophoneStatus() noexcept;
}
#endif
