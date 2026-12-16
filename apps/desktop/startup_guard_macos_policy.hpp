#pragma once

#include "apps/desktop/startup_guard.hpp"
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>

namespace voxgleam::desktop::singleton::mac_policy {

constexpr const char* bundleId(Scope scope) noexcept {
    switch (scope) {
        case Scope::production: return "app.voxgleam.desktop";
        case Scope::audioLab: return "app.voxgleam.desktop.audio-lab";
    }
    return nullptr;
}
struct Identity {
    std::int32_t pid{}, version{};
    std::uint32_t realUid{}, effectiveUid{}, auditUid{}, session{};
    bool operator==(const Identity&) const=default;
};

constexpr bool validLogin(Identity own, std::uint32_t accountUid) noexcept {
    constexpr auto invalid=std::numeric_limits<std::uint32_t>::max();
    return own.pid>1 && own.version>0 && accountUid!=0 &&
           accountUid==own.realUid && accountUid==own.effectiveUid &&
           accountUid==own.auditUid && own.session!=0 && own.session!=invalid;
}

inline std::string lockName(Scope scope) {
    if (const auto* id=bundleId(scope)) return std::string(id)+".lock";
    return {};
}

struct Bundle {
    std::string_view id, path, executable;
};

constexpr bool qualifiesOwner(std::int32_t ownerPid,Identity own,Identity owner) noexcept {
    return validLogin(own,own.realUid) && ownerPid>1 && ownerPid!=own.pid &&
           owner.pid==ownerPid && owner.version>0 && owner.realUid==own.realUid &&
           owner.effectiveUid==own.effectiveUid && owner.auditUid==own.auditUid && owner.session==own.session;
}

constexpr bool sameLaunchTarget(Scope scope, std::int32_t ownerPid, Identity own,
                                Identity before, Identity after, Bundle local, Bundle existing) noexcept {
    const auto* expected=bundleId(scope);
    return expected!=nullptr && qualifiesOwner(ownerPid,own,before) && before==after &&
           local.id==expected && existing.id==expected &&
           !local.path.empty() && local.path==existing.path &&
           !local.executable.empty() && local.executable==existing.executable;
}
}
