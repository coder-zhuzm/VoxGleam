#include "core/recording/windows_capture_bridge.hpp"
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <new>

namespace voxgleam::recording::windows_capture {
namespace {
class SystemExecutor final : public RefreshExecutor {
    struct Call {
        std::shared_ptr<RefreshWork> task;
        std::shared_ptr<std::atomic_bool> occupied;
    };
public:
    bool submit(std::shared_ptr<RefreshWork> work) noexcept override {
        if (!work || busy_->exchange(true,std::memory_order_acq_rel)) return false;
        auto* call=new(std::nothrow) Call{std::move(work),busy_};
        if (call && TrySubmitThreadpoolCallback(&run,call,nullptr)) return true;
        delete call;
        busy_->store(false,std::memory_order_release);
        return false;
    }
private:
    static void CALLBACK run(PTP_CALLBACK_INSTANCE,void* raw) noexcept {
        std::unique_ptr<Call> call(static_cast<Call*>(raw));
        // The WinRT reader enters MTA itself; it releases OS objects before
        // returning. Neither the work nor the callback holds a Bridge.
        call->task->read();
        call->occupied->store(false,std::memory_order_release);
        call->task->retired();
    }
    const std::shared_ptr<std::atomic_bool> busy_=std::make_shared<std::atomic_bool>(false);
};
}
std::shared_ptr<RefreshExecutor> systemRefreshExecutor() {
    static const auto shared=std::make_shared<SystemExecutor>();
    return shared;
}
}
#endif
