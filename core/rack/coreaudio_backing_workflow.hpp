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
    enum class Preparation { idle, reading, waitingStop, retiring, rejected };
    struct View {
        BackingState state;
        bool loading{},failed{};
        Preparation preparation{};
        // Only a successful mount on this lease is named as the cached track.
        std::shared_ptr<const BackingPreview> mounted, target;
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
        observe(&port,next);
        target_=preview;
        // Keep the mounted PCM while checking the selected file. Stop also
        // fences already queued Play commands; wait for the callback receipt
        // rather than treating an accepted stop request as completed.
        if (next.totalFrames && !port.controlBacking(next.key,{BackingAction::stop})) {
            finishReplacement(port,true);
            return false;
        }
        pending_.reset();
        retiringForReplacement_=false;
        preparation_=Preparation::reading;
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
            running_.store(false,std::memory_order_release);
            finishReplacement(port,true);
            return false;
        }
        return true;
    }
    void service(CoreAudioBackingPort* port) {
        if (!port) { cancel(); observe(nullptr,{}); return; }
        observe(port,port->backingState());
        {
            const std::lock_guard lock(mutex_);
            if (ready_ && wanted_ && ready_->job==wanted_ && ready_->key==view_.state.key)
                pending_=std::move(ready_);
            ready_.reset();
        }
        if (pending_) advanceReplacement(*port);
        publishView();
    }
    void cancel() noexcept {
        worker_.request_stop();
        wanted_=0;
        expected_={};
        expectedPort_=nullptr;
        pending_.reset();
        retiringForReplacement_=false;
        preparation_=Preparation::idle;
        target_.reset();
        view_={};
    }
    [[nodiscard]] View view() const noexcept { return view_; }

private:
    void observe(CoreAudioBackingPort* port,BackingState state) noexcept {
        if (port!=observedPort_ || state.key!=observed_) {
            cancel();
            mounted_.reset();
            observedPort_=port;
            observed_=state.key;
        }
        if(!state.totalFrames) mounted_.reset();
        view_.state=state;
    }
    void publishView() noexcept {
        view_.loading=wanted_!=0;
        view_.failed=preparation_==Preparation::rejected;
        view_.preparation=preparation_;
        view_.mounted=mounted_;
        view_.target=target_;
    }
    void finishReplacement(CoreAudioBackingPort& port,bool failed) noexcept {
        preparation_=failed?Preparation::rejected:Preparation::idle;
        const auto key=expected_;
        pending_.reset();
        wanted_=0;
        expected_={};
        expectedPort_=nullptr;
        retiringForReplacement_=false;
        observe(&port,port.backingState());
        if(!failed && key && view_.state.key==key && view_.state.totalFrames) {
            mounted_=std::move(target_);
        }
    }
    void advanceReplacement(CoreAudioBackingPort& port) {
        const auto selection=pending_->key;
        if (!selection || expectedPort_!=&port || selection!=view_.state.key) {cancel(); return;}
        if (!pending_->pcm) {finishReplacement(port,true); return;}
        const auto transportBusy=[&] {
            const auto& t=view_.state.transport;
            return t.callbackPlaying || t.stopPending || t.retiring;
        };
        if (transportBusy()) {
            preparation_=view_.state.transport.retiring || retiringForReplacement_
                         ?Preparation::retiring:Preparation::waitingStop;
            return;
        }
        if (view_.state.totalFrames) {
            // This is the commit point for retiring the old asset. There is
            // no rollback after the callback has released it. If authority
            // changes, do not mount anything to any other generation.
            if (retiringForReplacement_ || !port.controlBacking(selection,{BackingAction::remove})) {
                finishReplacement(port,true);
                return;
            }
            retiringForReplacement_=true;
            preparation_=Preparation::retiring;
            observe(&port,port.backingState());
            if (view_.state.key!=selection) return;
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
    BackingKey expected_{},observed_{};
    const CoreAudioBackingPort* expectedPort_{},*observedPort_{}; // compare only
    std::shared_ptr<const BackingPreview> mounted_,target_;
    Preparation preparation_{};
    bool retiringForReplacement_{};
    View view_{};
    std::jthread worker_;
};
}
