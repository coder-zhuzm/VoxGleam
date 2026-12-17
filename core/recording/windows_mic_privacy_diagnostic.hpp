#pragma once
#include <atomic>
#include <string_view>

namespace voxgleam::recording::windows_mic_privacy_diagnostic {
// App-wide diagnostic only. No device/route/permission-evidence type is
// exposed here. Even Allowed cannot authorize opening a particular input.
enum class Status { allowed, userPromptRequired, denied, notDeclared, unsupported, unknown };
enum class Observation { returnedEnum, unsupported, failed };
struct Raw { Observation kind{Observation::failed}; int state{-1}; };
[[nodiscard]] constexpr Status normalize(Raw raw) noexcept {
    if (raw.kind==Observation::unsupported) return Status::unsupported;
    if (raw.kind!=Observation::returnedEnum) return Status::unknown;
    // Microsoft AppCapabilityAccessStatus; asserted again against SDK enums.
    switch (raw.state) {
        case 0: case 2: return Status::denied;
        case 1: return Status::notDeclared;
        case 3: return Status::userPromptRequired;
        case 4: return Status::allowed;
        default: return Status::unknown;
    }
}
[[nodiscard]] constexpr std::string_view name(Status s) noexcept {
    switch (s) {
        case Status::allowed: return "Allowed";
        case Status::userPromptRequired: return "UserPromptRequired";
        case Status::denied: return "Denied";
        case Status::notDeclared: return "NotDeclared";
        case Status::unsupported: return "Unsupported";
        default: return "Unknown";
    }
}

class ExplicitCheck final {
public:
    explicit ExplicitCheck(bool explicitClickOrCommand=false) noexcept :available_(explicitClickOrCommand) {}
    // Nothing is read on construction. Each explicit action can be consumed
    // once. This is bookkeeping for a diagnostic, not a permission grant.
    [[nodiscard]] bool consume() noexcept {return available_.exchange(false,std::memory_order_acq_rel);}
private:
    std::atomic_bool available_;
};

// Runtime enable is separate from an explicit check. An unsupported, failed,
// incomplete or future OS result never becomes a positive diagnostic.
template<class Source>
[[nodiscard]] Status check(ExplicitCheck& action,bool optInDiagnostic,Source&& source) noexcept {
    if (!optInDiagnostic || !action.consume()) return Status::unknown;
    try {return normalize(source());} catch(...) {return Status::unknown;}
}
#if defined(_WIN32) && defined(VOXGLEAM_ENABLE_WINDOWS_MIC_PRIVACY_DIAGNOSTIC) && VOXGLEAM_ENABLE_WINDOWS_MIC_PRIVACY_DIAGNOSTIC
// On a dedicated diagnostic worker or private console; compiled only for the
// independent optional target. No RequestAccess, registry or audio APIs.
[[nodiscard]] Status checkNative(ExplicitCheck&) noexcept;
#endif
}
