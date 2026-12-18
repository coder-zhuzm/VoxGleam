#include "core/recording/windows_mic_consent_candidate.hpp"
#if defined(_WIN32) && defined(VOXGLEAM_COMPILE_WINDOWS_MIC_CONSENT_CANDIDATE)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Security.Authorization.AppCapabilityAccess.h>

namespace voxgleam::recording::windows_mic_consent {
namespace {
namespace app=winrt::Windows::Security::Authorization::AppCapabilityAccess;
namespace wf=winrt::Windows::Foundation;
using Status=app::AppCapabilityAccessStatus;
std::atomic_bool processPending{}; // one unresolved request in this developer candidate process

[[nodiscard]] Access translate(Status status) noexcept {
    switch (status) {
        case Status::Allowed: return Access::allowed;
        case Status::DeniedByUser:
        case Status::DeniedBySystem: return Access::denied;
        case Status::NotDeclaredByApp: return Access::notDeclared;
        case Status::UserPromptRequired: return Access::promptRequired;
        default: return Access::unknown;
    }
}
static_assert(static_cast<int>(Status::Allowed)==4);

class NativePort final : public Port {
public:
    explicit NativePort(HWND window)
        :window_(window),thread_(GetCurrentThreadId()),process_(GetCurrentProcessId()),
         changed_(std::make_shared<std::atomic_bool>(false)) {}
    ~NativePort() override {
        if (subscribed_) object_.AccessChanged(subscription_);
        // Destruction cannot assert that Windows retired a possibly issued
        // prompt. If a caller discards an unresolved port, the slot stays
        // latched until process exit; there is no automatic retry.
    }

    Launch start(const StartWindow& gesture) noexcept override {
        if (used_ || !foreground()) return Launch::notStarted;
        used_=true;
        try {
            // AppCapability::Create binds current process/app user. Do not
            // use the alternate other-PID/user API or a diagnostic object.
            object_=app::AppCapability::Create(L"microphone");
            if (!object_ || object_.CapabilityName()!=L"microphone") return Launch::notStarted;
            subscription_=object_.AccessChanged([flag=changed_](const app::AppCapability&,
                          const app::AppCapabilityAccessChangedEventArgs&) noexcept {
                flag->store(true,std::memory_order_release); // revoke only, never consult status here
            });
            subscribed_=true;
            if (!monitorCurrent() || !foreground() || processPending.exchange(true)) return Launch::notStarted;
            if (!gesture.claim()) {
                processPending.store(false);
                return Launch::notStarted;
            }
            // After the single-use check, no other message-pumping call
            // intervenes before asking Windows from this same STA.
            ownsPending_=true;
            operation_=object_.RequestAccessAsync();
            return operation_?Launch::pending:Launch::uncertain;
        } catch (...) {
            return ownsPending_?Launch::uncertain:Launch::notStarted;
        }
    }

    std::optional<Terminal> poll() noexcept override {
        if (!ownsPending_ || !operation_ || !sameSta()) return {};
        wf::AsyncStatus state{};
        try {state=operation_.Status();}
        catch (...) {return {};}
        if (state!=wf::AsyncStatus::Completed && state!=wf::AsyncStatus::Error &&
            state!=wf::AsyncStatus::Canceled) return {};
        Access result=Access::unknown;
        if (state==wf::AsyncStatus::Completed) {
            try {result=translate(operation_.GetResults());}
            catch (...) {}
        }
        // Status was terminal even if GetResults was unavailable. Never
        // convert cancel/error, HRESULT, or the event observer into Allowed.
        try {operation_.Close();} catch (...) {}
        operation_=nullptr;
        terminalAllowed_=result==Access::allowed;
        ownsPending_=false;
        processPending.store(false);
        return Terminal{result};
    }

    bool monitorCurrent() const noexcept override {
        return subscribed_ && subscription_.value && !changed_->load(std::memory_order_acquire);
    }
    Access check() noexcept override {
        if (!terminalAllowed_ || !foreground() || !monitorCurrent()) return Access::unknown;
        try {
            const auto current=translate(object_.CheckAccess());
            return monitorCurrent()?current:Access::unknown;
        } catch (...) {return Access::unknown;}
    }

private:
    [[nodiscard]] bool sameSta() const noexcept {
        if (GetCurrentThreadId()!=thread_ || GetCurrentProcessId()!=process_) return false;
        APTTYPE apt{};
        APTTYPEQUALIFIER qualifier{};
        return CoGetApartmentType(&apt,&qualifier)==S_OK &&
               (apt==APTTYPE_STA || apt==APTTYPE_MAINSTA);
    }
    [[nodiscard]] bool foreground() const noexcept {
        if (!sameSta() || !window_ || !IsWindowVisible(window_) ||
            GetAncestor(window_,GA_ROOT)!=window_) return false;
        DWORD pid{};
        return GetWindowThreadProcessId(window_,&pid)==thread_ && pid==process_ &&
               GetForegroundWindow()==window_;
    }
    const HWND window_;
    const DWORD thread_,process_;
    const std::shared_ptr<std::atomic_bool> changed_;
    app::AppCapability object_{nullptr};
    wf::IAsyncOperation<Status> operation_{nullptr};
    winrt::event_token subscription_{};
    bool used_{},subscribed_{},ownsPending_{},terminalAllowed_{};
};
}

std::unique_ptr<Port> developerPort(void* ownerHwnd) {
    if (!ownerHwnd) return {};
    return std::make_unique<NativePort>(static_cast<HWND>(ownerHwnd));
}
}
#endif
