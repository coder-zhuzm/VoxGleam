#pragma once
#include "core/rack/coreaudio_backing_port.hpp"
#include <mutex>
#include <thread>

namespace voxgleam::rack::core_audio {

// Decodes outside both the native owner and render threads. One running job,
// one replacement; stale results cannot reach another output generation.
class BackingWorkflow final {
    struct Ready {
        Id job{};
        BackingKey key;
        std::optional<PreparedRackBacking> pcm;
    };
public:
    struct View {
        BackingState state;
        bool loading{},failed{};
    };
    BackingWorkflow()=default;
    BackingWorkflow(const BackingWorkflow&)=delete;
    BackingWorkflow& operator=(const BackingWorkflow&)=delete;
    ~BackingWorkflow(){ cancel(); } // worker_ joins before its mailbox is destroyed

    [[nodiscard]] bool prepare(CoreAudioBackingPort& port,std::shared_ptr<const BackingPreview> preview) {
        const auto next=port.backingState();
        if (!next.key || !preview || running_.load(std::memory_order_acquire) ||
            epoch_==std::numeric_limits<Id>::max()) return false;
        if (worker_.joinable()) worker_.join(); // prior worker already completed
        if (!port.controlBacking(next.key,{BackingAction::remove})) return false;
        pending_.reset();
        failed_=false;
        expected_=next.key;
        wanted_=++epoch_;
        running_.store(true,std::memory_order_release);
        try {
            worker_=std::jthread([this,preview=std::move(preview),job=wanted_,key=expected_](std::stop_token stop) {
                Ready r{job,key,{}};
                try { r.pcm=loadPreviewPcm(*preview,key.rate,stop); } catch (...) {}
                { const std::lock_guard lock(mutex_); ready_=std::move(r); }
                running_.store(false,std::memory_order_release);
            });
        } catch (...) {
            wanted_=0;
            running_.store(false,std::memory_order_release);
            failed_=true;
            return false;
        }
        return true;
    }
    void service(CoreAudioBackingPort* port) {
        view_={};
        if (!port) { cancel(); return; }
        view_.state=port->backingState();
        if (wanted_ && view_.state.key!=expected_) cancel();
        {
            const std::lock_guard lock(mutex_);
            if (ready_ && wanted_ && ready_->job==wanted_ && ready_->key==view_.state.key)
                pending_=std::move(ready_);
            ready_.reset();
        }
        if (pending_ && !view_.state.transport.retiring) {
            try {
                failed_=!pending_->pcm || !port->mountBacking(pending_->key,*pending_->pcm);
            } catch (...) { failed_=true; }
            pending_.reset();
            wanted_=0;
            view_.state=port->backingState();
        }
        view_.loading=wanted_!=0;
        view_.failed=failed_;
    }
    void cancel() noexcept {
        worker_.request_stop();
        wanted_=0;
        expected_={};
        pending_.reset();
        failed_=false;
        view_={};
    }
    [[nodiscard]] View view() const noexcept { return view_; }

private:
    std::mutex mutex_;
    std::optional<Ready> ready_,pending_;
    std::atomic_bool running_{};
    Id epoch_{},wanted_{};
    BackingKey expected_{};
    bool failed_{};
    View view_{};
    std::jthread worker_;
};
}
