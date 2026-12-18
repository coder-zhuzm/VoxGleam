#pragma once
#include "core/recording/windows_capture_selector.hpp"

namespace voxgleam::recording::windows_capture {
namespace sel=windows_capture_selector;
// Capture enumeration only. No permission prompts, graph/transport calls or
// callback to Bridge. A supplied reader lives through its last worker read.
class RefreshReader {
public:
    virtual ~RefreshReader()=default;
    virtual sel::Read read(const sel::Refresh&)=0; // dedicated worker, claim the exact ticket once
};
#ifdef _WIN32
class NativeRefreshReader final : public RefreshReader {
public:
    sel::Read read(const sel::Refresh& ticket) override {
        return sel::readNativeAfterRefresh(ticket); // initializes its own WinRT MTA
    }
};
#endif

class RefreshWork {
public:
    virtual ~RefreshWork()=default;
    // The executor calls read off-owner, then retires the work once its
    // native call and executor lease are both complete.
    virtual void read() noexcept=0;
    virtual void retired() noexcept=0;
};
class RefreshExecutor {
public:
    virtual ~RefreshExecutor()=default;
    // False means no work was queued. Neither callback may run inline.
    [[nodiscard]] virtual bool submit(std::shared_ptr<RefreshWork>) noexcept=0;
};
#ifdef _WIN32
// Process-wide single-slot Windows thread-pool executor. No capture authority.
[[nodiscard]] std::shared_ptr<RefreshExecutor> systemRefreshExecutor();
#endif
struct RefreshPorts {
    std::shared_ptr<RefreshReader> reader;
    std::shared_ptr<RefreshExecutor> executor;
};


// UI-thread only: owns no Session or platform transport and never commits
// a worker result by itself. The owner must invalidate its Session on
// cancel/leave/destruction and accept the exact returned ticket on its own
// thread. A running reader remains single-slot until it actually retires.
enum class RefreshState { idle, reading, retiring };
class AsyncRefresh final {
public:
    struct Completed {sel::Refresh ticket;sel::Read read;};
    explicit AsyncRefresh(RefreshPorts ports={}) noexcept : ports_(std::move(ports)) {}
    AsyncRefresh(const AsyncRefresh&)=delete;
    AsyncRefresh& operator=(const AsyncRefresh&)=delete;
    [[nodiscard]] bool supplied() const noexcept {return ports_.reader || ports_.executor;}
    [[nodiscard]] bool available() const noexcept {return ports_.reader && ports_.executor;}
    [[nodiscard]] bool request(const sel::Refresh& ticket) {
        if (!available() || task_ || !ticket.active()) return false;
        auto work=std::make_shared<Task>(ticket,ports_.reader);
        task_=work;
        if (ports_.executor->submit(std::move(work))) return true;
        task_.reset();
        return false;
    }
    [[nodiscard]] RefreshState state() const noexcept {
        if (!task_) return RefreshState::idle;
        return task_->ticket.active()?RefreshState::reading:RefreshState::retiring;
    }
    [[nodiscard]] sel::Revision revision() const noexcept {
        return task_?task_->ticket.revision():0;
    }
    [[nodiscard]] std::optional<Completed> take() noexcept {
        if (!task_ || !task_->done.load(std::memory_order_acquire)) return {};
        auto work=std::move(task_);
        return Completed{work->ticket,std::move(work->result)};
    }
private:
    struct Task final : RefreshWork {
        Task(sel::Refresh exact,std::shared_ptr<RefreshReader> source)
            :ticket(std::move(exact)),reader(std::move(source)) {}
        void read() noexcept override {
            try {if(ticket.active()) result=reader->read(ticket);}
            catch (...) {}
        }
        void retired() noexcept override {done.store(true,std::memory_order_release);}
        const sel::Refresh ticket;
        const std::shared_ptr<RefreshReader> reader;
        sel::Read result;
        std::atomic_bool done{};
    };
    const RefreshPorts ports_;
    std::shared_ptr<Task> task_;
};
}
