#pragma once
#include "core/rack/coreaudio_backing_port.hpp"
#include <mutex>
#include <thread>

namespace voxgleam::rack::core_audio {

// Decodes outside both the native owner and render threads. One running job,
// one replacement; stale results cannot reach another output generation.
// Stop the old asset, but retain it during decode. Only a valid, authorized
// replacement may request its retirement, and neither asset auto-plays.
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
        if (!next.key || !preview || wanted_ || next.transport.retiring ||
            running_.load(std::memory_order_acquire) ||
            epoch_==std::numeric_limits<Id>::max()) return false;
        if (worker_.joinable()) worker_.join(); // prior worker already completed
        // Keep the mounted PCM while checking the selected file. Stop also
        // fences already queued Play commands; wait for the callback receipt
        // rather than treating an accepted stop request as completed.
        if (next.totalFrames && !port.controlBacking(next.key,{BackingAction::stop})) return false;
        pending_.reset();
        retiringForReplacement_=false;
        failed_=false;
        expected_=next.key;
        expectedPort_=&port;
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
            expected_={};
            expectedPort_=nullptr;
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
        if (wanted_ && (port!=expectedPort_ || view_.state.key!=expected_)) {
            const auto observed=view_.state;
            cancel();
            view_.state=observed;
        }
        {
            const std::lock_guard lock(mutex_);
            if (ready_ && wanted_ && ready_->job==wanted_ && ready_->key==view_.state.key)
                pending_=std::move(ready_);
            ready_.reset();
        }
        if (pending_) advanceReplacement(*port);
        view_.loading=wanted_!=0;
        view_.failed=failed_;
    }
    void cancel() noexcept {
        worker_.request_stop();
        wanted_=0;
        expected_={};
        expectedPort_=nullptr;
        pending_.reset();
        retiringForReplacement_=false;
        failed_=false;
        view_={};
    }
    [[nodiscard]] View view() const noexcept { return view_; }

private:
    void finishReplacement(CoreAudioBackingPort& port,bool failed) noexcept {
        failed_=failed;
        pending_.reset();
        wanted_=0;
        expected_={};
        expectedPort_=nullptr;
        retiringForReplacement_=false;
        view_.state=port.backingState();
    }
    void advanceReplacement(CoreAudioBackingPort& port) {
        const auto selection=pending_->key;
        if (!selection || selection!=view_.state.key) {cancel(); return;}
        if (!pending_->pcm) {finishReplacement(port,true); return;}
        const auto transportBusy=[&] {
            const auto& t=view_.state.transport;
            return t.callbackPlaying || t.stopPending || t.retiring;
        };
        if (transportBusy()) return;
        if (view_.state.totalFrames) {
            // This is the commit point for retiring the old asset. There is
            // no rollback after the callback has released it. If authority
            // changes, do not mount anything to any other generation.
            if (retiringForReplacement_ || !port.controlBacking(selection,{BackingAction::remove})) {
                finishReplacement(port,true);
                return;
            }
            retiringForReplacement_=true;
            view_.state=port.backingState();
            if (view_.state.key!=selection) {
                const auto observed=view_.state;
                cancel();
                view_.state=observed;
                return;
            }
            if (transportBusy() || view_.state.totalFrames) return;
        }
        try {
            finishReplacement(port,!port.mountBacking(selection,*pending_->pcm));
        } catch (...) {
            finishReplacement(port,true);
        }
    }
    std::mutex mutex_;
    std::optional<Ready> ready_,pending_;
    std::atomic_bool running_{};
    Id epoch_{},wanted_{};
    BackingKey expected_{};
    const CoreAudioBackingPort* expectedPort_{}; // comparison only; ownership remains with caller
    bool failed_{},retiringForReplacement_{};
    View view_{};
    std::jthread worker_;
};
}
