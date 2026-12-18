#include "core/recording/windows_capture_live_inventory.hpp"
#if defined(_WIN32) && defined(VOXGLEAM_COMPILE_WINDOWS_LIVE_CAPTURE_WATCH_FIXTURE)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <array>
#include <stdexcept>
#include <string_view>
#include <winrt/Windows.Devices.Enumeration.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.Devices.h>

namespace voxgleam::recording::windows_capture_live_inventory {
namespace {
namespace dev=winrt::Windows::Devices::Enumeration;
namespace media=winrt::Windows::Media::Devices;
using Owner=std::shared_ptr<const bool>;
const Owner& currentOwner() {
    static thread_local const auto identity=std::make_shared<const bool>(true);
    return identity;
}
// Redact a provider accidentally putting the native ID into the friendly
// name before truncating it. The underlying native selection stays exact.
constexpr std::wstring_view displayCandidate(std::wstring_view name,std::wstring_view exact) noexcept {
    return !exact.empty() && name.find(exact)==std::wstring_view::npos ? name.substr(0,96) : std::wstring_view{};
}
static_assert(displayCandidate(L"Built-in microphone",L"opaque-interface")==L"Built-in microphone");
static_assert(displayCandidate(L"Microphone "
    L"01234567890123456789012345678901234567890123456789"
    L"01234567890123456789012345678901234567890123456789"
    L"opaque-interface",L"opaque-interface").empty());
}
struct NativeWatch::Impl {
    dev::DeviceWatcher watcher{nullptr};
    const std::shared_ptr<WatchEpoch> scope=std::make_shared<WatchEpoch>();
    const Owner owner=currentOwner();
    std::array<winrt::event_token,5> hooks{};
    bool started{};

    void launch() {
        const auto filter=media::MediaDevice::GetAudioCaptureSelector();
        if(filter.empty() || filter.size()>sel::maxIdUnits) throw std::runtime_error("invalid AudioCapture selector");
        watcher=dev::DeviceInformation::CreateWatcher(filter,nullptr,dev::DeviceInformationKind::DeviceInterface);
        if(!watcher) throw std::runtime_error("DeviceInterface watcher not available");
        std::weak_ptr<WatchEpoch> weak(scope);
        hooks[0]=watcher.Added([weak](const auto&,const dev::DeviceInformation& item) noexcept {
            const auto live=weak.lock();
            if(!live || !live->acceptingInitialAddition()) return;
            try {
                if(!item || item.Kind()!=dev::DeviceInformationKind::DeviceInterface) {live->revoke(); return;}
                const auto id=item.Id();
                if(id.empty() || id.size()>sel::maxIdUnits) {live->revoke(); return;}
                const auto name=item.Name();
                const std::wstring_view exact(id.c_str(),id.size());
                const auto wanted=displayCandidate({name.c_str(),name.size()},exact);
                live->added({std::wstring(exact),std::wstring(wanted),
                             item.IsEnabled(),true});
            } catch(...) {live->revoke();}
        });
        const auto forget=[weak](const auto&,const auto&) noexcept {if(auto live=weak.lock()) live->revoke();};
        hooks[1]=watcher.Updated(forget);
        hooks[2]=watcher.Removed(forget);
        hooks[3]=watcher.EnumerationCompleted([weak](const auto&,const auto&) noexcept {
            if(auto live=weak.lock()) live->enumerationCompleted();
        });
        hooks[4]=watcher.Stopped(forget);
        started=true;
        watcher.Start();
    }
    void stopIfActive() const noexcept try {
        if(!watcher || !started) return;
        const auto state=watcher.Status();
        if(state==dev::DeviceWatcherStatus::Started || state==dev::DeviceWatcherStatus::EnumerationCompleted)
            watcher.Stop();
    } catch(...) {}
    Phase phase() const noexcept try {
        if(currentOwner()!=owner || !watcher) return Phase::revoked;
        const auto state=scope->phase();
        if(state==Phase::ready && watcher.Status()!=dev::DeviceWatcherStatus::EnumerationCompleted)
            scope->revoke();
        const auto final=scope->phase();
        if(final==Phase::revoked) stopIfActive();
        return final;
    } catch(...) {
        scope->revoke();
        stopIfActive();
        return Phase::revoked;
    }
    ~Impl() {
        scope->revoke(); // stale before WinRT stop/removal may dispatch anything
        if(!watcher) return;
        stopIfActive();
        try {if(hooks[0].value) watcher.Added(hooks[0]);} catch(...) {}
        try {if(hooks[1].value) watcher.Updated(hooks[1]);} catch(...) {}
        try {if(hooks[2].value) watcher.Removed(hooks[2]);} catch(...) {}
        try {if(hooks[3].value) watcher.EnumerationCompleted(hooks[3]);} catch(...) {}
        try {if(hooks[4].value) watcher.Stopped(hooks[4]);} catch(...) {}
    }
};

NativeWatch::NativeWatch(std::unique_ptr<Impl> watch) noexcept :watch_(std::move(watch)) {}
NativeWatch::~NativeWatch()=default;
std::unique_ptr<NativeWatch> NativeWatch::start(Action action) noexcept try {
    if(action!=Action::explicitRefresh) return {};
    APTTYPE apartment{};
    APTTYPEQUALIFIER kind{};
    if(CoGetApartmentType(&apartment,&kind)!=S_OK) return {}; // owner initialized WinRT
    auto watch=std::make_unique<Impl>();
    watch->launch();
    return std::unique_ptr<NativeWatch>(new NativeWatch(std::move(watch)));
} catch(...) {return {};}
Phase NativeWatch::phase() const noexcept {return watch_?watch_->phase():Phase::revoked;}
std::vector<Row> NativeWatch::rows() const {
    return phase()==Phase::ready?watch_->scope->rows():std::vector<Row>{};
}
std::optional<NativeSelection> NativeWatch::choose(const Row& row) const {
    if(phase()!=Phase::ready) return {};
    auto selected=watch_->scope->pin(row);
    if(!selected || !selected->live()) return {};
    return NativeSelection(std::move(*selected));
}
}
#endif
