#pragma once
#include "apps/desktop/take_output_panel.hpp"
#include "core/rack/stream_session.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <memory>
#include <limits>
#include <mutex>
#include <optional>
#include <utility>

namespace desktop {

// Does not acquire a device, change input permissions, select a fallback, or
// start an output. A real D4 adapter must provide an exact, approved lease
// AFTER native readiness and take responsibility for the callback lifetime.
// The bridge begins closed; catalog state and a restored project are never
// sufficient. Attach only after the native callback has handed off ownership.
class RackTakeBridge final {
public:
    using Id = voxgleam::rack::Id;
    struct Lease {
        takeRouting::OpenedGraph opened;
        bool captureConsent{}, outputConsent{};
    };
    struct SavedSignal {
        unsigned rate{}; // Keep the published duration valid after the route closes.
        std::array<std::uint64_t,4> clippedSamples{};
        takeRecording::Tracks tracks{}; // the accepted request, not the next UI selection
    };
    struct View {
        Id epoch{};
        unsigned rate{};
        bool ready{}, busy{};
        takeRouting::Pairs pairs;
        takeRouting::DualControls controls;
        takeRouting::BusMeter monitor, stream;
        OutputNotice note{OutputNotice::unavailable};
        std::uint64_t frames{};
        SavedSignal saved{};
    };

    // Serialized non-RT device/disk owner. Keep the bridge alive until the
    // real backend provides closedAndDrained (including events/late callbacks).
    // Never call these owner functions concurrently or from the audio/UI thread.
    [[nodiscard]] bool adoptQuiescent(const Lease& lease) noexcept {
        if (epoch_ || !lease.captureConsent || !lease.outputConsent ||
            lease.opened.epoch > (std::numeric_limits<Id>::max() >> controlShift) ||
            !graph_.connectQuiescent(lease.opened)) return false;
        epoch_=lease.opened.epoch;
        rate_=lease.opened.rate;
        pairs_=lease.opened.ready;
        notice_=OutputNotice::ready;
        finalFrames_=0; saved_={};
        pendingFaultNotice_=false;
        wasCapturing_=false;
        firstDisplay_=0;
        frameDisplay_.store(0);
        monitorMeter_.store(0); streamMeter_.store(0);
        drop_.store(takeRouting::GraphDrop::none);
        control_.store(pack(epoch_,{}),std::memory_order_release); // ALL outputs off
        bound_.store(epoch_,std::memory_order_release);
        publish();
        return true;
    }
    [[nodiscard]] bool closed(Id id,voxgleam::rack::CloseReceipt close) noexcept {
        if (id!=epoch_ || close!=voxgleam::rack::CloseReceipt::closedAndDrained ||
            !graph_.closedAndDrained(id)) return false;
        finishIfReady();
        bound_.store(0,std::memory_order_release);
        control_.store(0,std::memory_order_release);
        epoch_=0; rate_=0; pairs_={};
        if(notice_==OutputNotice::ready || notice_==OutputNotice::queued ||
           notice_==OutputNotice::recording || notice_==OutputNotice::stopping)
            notice_=OutputNotice::unavailable;
        publish();
        return true;
    }

    // Native event (or owner requested teardown): invalidates output
    // immediately; releasing file/native resources is NOT an event task.
    [[nodiscard]] bool invalidate(Id id) noexcept {
        if (!graph_.revoke(id)) return false;
        rememberDrop(takeRouting::GraphDrop::routeClosed);
        return true;
    }
    // RT single producer: no mailbox mutex, allocations, filesystem, UI, or
    // policy decisions. The adapter still applies its last native send gate
    // with maySend(). If either says no, silence/drop; never replay a block.
    [[nodiscard]] takeRouting::GraphResult render(Id id,const takeRouting::GraphBlock& b,
                                               takeRouting::DualOutputs outputs) noexcept {
        const auto word=control_.load(std::memory_order_acquire);
        const auto c=(word>>controlShift)==id?unpack(word):takeRouting::DualControls{};
        const auto out=graph_.render(id,b,outputs,c);
        if (bound_.load(std::memory_order_acquire)!=id || !id) return out;
        if (!out.usable() || !maySend(id)) {
            monitorMeter_.store(0,std::memory_order_relaxed);
            streamMeter_.store(0,std::memory_order_relaxed);
            rememberDrop(out.drop==takeRouting::GraphDrop::none
                         ?takeRouting::GraphDrop::routeClosed:out.drop);
            return out;
        }
        monitorMeter_.store(encodeMeter(out.buses.monitor),std::memory_order_relaxed);
        streamMeter_.store(encodeMeter(out.buses.stream),std::memory_order_relaxed);
        if (out.take==takeRouting::TakePhase::capturing) {
            if (!wasCapturing_) firstDisplay_=b.firstFrame;
            frameDisplay_.store(b.firstFrame-firstDisplay_+b.frames,std::memory_order_relaxed);
            wasCapturing_=true;
        } else wasCapturing_=false;
        return out;
    }
    [[nodiscard]] bool maySend(Id id) const noexcept { return graph_.canSubmit(id); }

    // Owner's periodic worker tick. Locks only to move UI requests / publish
    // small snapshots, never during disk work or a graph/native stop.
    void service() {
        std::optional<Start> start;
        Id stop=0;
        {
            std::scoped_lock guard(mail_);
            start=std::move(start_); start_.reset();
            stop=std::exchange(stop_,0);
        }
        if (start) {
            if (start->epoch==epoch_ && maySend(epoch_) && stop==epoch_)
                notice_=OutputNotice::noFrames; // cancelled before owner ever created a take
            else if (start->epoch==epoch_ && maySend(epoch_)) begin(*start);
            else if (start->epoch==epoch_) notice_=OutputNotice::captureLost;
        }
        if (stop && stop==epoch_ && maySend(epoch_)) (void)graph_.requestStop(stop);
        finishIfReady();
        publish();
    }

    // JUCE message thread: read snapshots and post bounded explicit intents.
    // Capturing and queued state never depend on filesystem calls here.
    // Copy the committed path and its metadata under the same mailbox lock.
    // A separate publishedTake() lookup could race with the next start.
    [[nodiscard]] View view(std::filesystem::path* committedPath=nullptr) const {
        std::scoped_lock guard(mail_);
        auto copy=view_;
        copy.ready=graph_.canSubmit(copy.epoch);
        if(start_) {copy.busy=true; copy.note=OutputNotice::queued;}
        if(stop_ && copy.busy) copy.note=OutputNotice::stopping;
        if (!copy.ready) {
            copy.pairs={}; copy.controls={}; copy.monitor={}; copy.stream={};
            if (copy.busy) copy.note=faultNotice(drop_.load(std::memory_order_acquire));
            else if(copy.note==OutputNotice::ready || copy.note==OutputNotice::queued ||
                    copy.note==OutputNotice::recording || copy.note==OutputNotice::stopping)
                copy.note=OutputNotice::unavailable;
        } else {
            const auto word=control_.load(std::memory_order_acquire);
            copy.controls=(word>>controlShift)==copy.epoch?unpack(word):takeRouting::DualControls{};
            copy.monitor=decodeMeter(monitorMeter_.load(std::memory_order_relaxed));
            copy.stream=decodeMeter(streamMeter_.load(std::memory_order_relaxed));
            if(view_.note==OutputNotice::recording || view_.note==OutputNotice::stopping ||
               view_.note==OutputNotice::writing)
                copy.frames=frameDisplay_.load(std::memory_order_relaxed);
        }
        if(committedPath) {
            if(copy.note==OutputNotice::saved) *committedPath=publishedPath_;
            else committedPath->clear();
        }
        return copy;
    }
    [[nodiscard]] bool postStart(Id id,const std::filesystem::path& folder,takeRecording::Tracks tracks,
                                 bool interruptedRecovery=false) {
        if (folder.empty() || !folder.is_absolute() || !(tracks.raw || tracks.dry || tracks.wet || tracks.mix))
            return false;
        std::scoped_lock guard(mail_);
        if (!id || id!=view_.epoch || !graph_.canSubmit(id) || view_.busy || start_ || stop_) return false;
        start_=Start{id,folder,tracks,interruptedRecovery};
        // Also guards against a second UI request while the owner moves start_
        // and validates the exact path / prepares the files.
        view_.busy=true;
        view_.note=OutputNotice::queued;
        view_.frames=0;
        view_.saved={};
        return true;
    }
    // An exact successful receipt, available to a future explicit "show
    // take" action. Neither this bridge nor the panel opens external apps.
    [[nodiscard]] std::optional<std::filesystem::path> publishedTake() const {
        std::scoped_lock guard(mail_);
        if (view_.note != OutputNotice::saved || publishedPath_.empty()) return {};
        return publishedPath_;
    }
    [[nodiscard]] bool postStop(Id id) {
        std::scoped_lock guard(mail_);
        if (!id || id!=view_.epoch || !view_.busy || !graph_.canSubmit(id)) return false;
        stop_=id;
        return true;
    }
    [[nodiscard]] bool postMix(Id id,takeRouting::DualControls c) {
        std::scoped_lock guard(mail_);
        if (!id || id!=view_.epoch || !graph_.canSubmit(id) ||
            (c.monitor.enabled && !view_.pairs.monitor) ||
            (c.stream.enabled && !view_.pairs.stream) ||
            !validGain(c.monitor.gain) || !validGain(c.stream.gain)) return false;
        c.monitorVoice=c.monitor.enabled && c.monitorVoice;
        control_.store(pack(id,c),std::memory_order_release);
        return true;
    }

private:
    struct Start {
        Id epoch;
        std::filesystem::path folder;
        takeRecording::Tracks tracks;
        bool interruptedRecovery;
    };
    static constexpr unsigned controlShift=24;
    static_assert(std::atomic<Id>::is_always_lock_free);
    static_assert(std::atomic<unsigned>::is_always_lock_free);
    static_assert(std::atomic<takeRouting::GraphDrop>::is_always_lock_free);
    static bool validGain(float g) noexcept { return std::isfinite(g) && g>=0.f && g<=2.f; }
    static Id pack(Id epoch,takeRouting::DualControls c) noexcept {
        return (epoch<<controlShift)
            | (Id(std::lround(c.monitor.gain*100.f))<<8)
            | (Id(std::lround(c.stream.gain*100.f))<<16)
            | (c.monitor.enabled?1u:0u) | (c.monitor.mute?2u:0u)
            | (c.stream.enabled?4u:0u) | (c.stream.mute?8u:0u) | (c.monitorVoice?16u:0u);
    }
    static takeRouting::DualControls unpack(Id v) noexcept {
        return {{bool(v&1),bool(v&2),float((v>>8)&255)/100.f},
                {bool(v&4),bool(v&8),float((v>>16)&255)/100.f},bool(v&16)};
    }
    static unsigned encodeMeter(takeRouting::BusMeter m) noexcept {
        return unsigned(std::lround(m.peak*1000.f)) | (m.active?65536u:0u) | (m.limited?131072u:0u);
    }
    static takeRouting::BusMeter decodeMeter(unsigned v) noexcept {
        return {bool(v&65536u),float(v&65535u)/1000.f,bool(v&131072u)};
    }
    void rememberDrop(takeRouting::GraphDrop fault) noexcept {
        auto none=takeRouting::GraphDrop::none;
        drop_.compare_exchange_strong(none,fault,std::memory_order_release);
    }
    void begin(const Start& s) {
        namespace fs=std::filesystem;
        finalFrames_=0;
        frameDisplay_.store(0,std::memory_order_relaxed);
        try {
            std::error_code e;
            const auto folder=fs::canonical(s.folder,e);
            // Never follow a retargeted symlink/alias from the remembered UI
            // directory, create a new root, or guess another destination.
            if(e || folder!=s.folder || !fs::is_directory(folder,e) || e) {
                notice_=OutputNotice::directoryUnavailable;
                return;
            }
            if(takeCounter_==std::numeric_limits<std::uint64_t>::max()) {
                notice_=OutputNotice::writeFailed;
                return;
            }
            const auto stamp=std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
            auto dest=folder/("Take-"+std::to_string(stamp)+"-"+std::to_string(++takeCounter_));
            const auto accepted=graph_.requestTake(s.epoch,dest,s.tracks,s.interruptedRecovery);
            if(accepted.result==takeRouting::TakeStart::requested) {
                pendingPath_=std::move(dest);
                pendingTracks_=s.tracks;
                notice_=OutputNotice::queued;
            }
            else if(accepted.writer==takeRecording::TakeStatus::destinationExists) notice_=OutputNotice::targetExists;
            else if(!maySend(s.epoch)) notice_=OutputNotice::captureLost;
            else notice_=OutputNotice::writeFailed;
        } catch(...) { notice_=OutputNotice::writeFailed; }
    }
    static OutputNotice faultNotice(takeRouting::GraphDrop d) noexcept {
        if(d==takeRouting::GraphDrop::discontinuity) return OutputNotice::frameGap;
        if(d==takeRouting::GraphDrop::invalidAudio) return OutputNotice::invalidAudio;
        return OutputNotice::captureLost;
    }
    void finishIfReady() noexcept {
        // Graph can release its terminal writer before the adapter-facing
        // callback records the more specific drop. Retire the file safely
        // first, then refine the terminal notice when that reason arrives.
        if(pendingFaultNotice_) {
            const auto d=drop_.load(std::memory_order_acquire);
            if(d!=takeRouting::GraphDrop::none) {notice_=faultNotice(d); pendingFaultNotice_=false;}
        }
        const auto done=graph_.service();
        if(!done) return;
        finalFrames_=done->writer.frames;
        if(done->writer.status==takeRecording::TakeStatus::published) {
            pathReceipt_=std::move(pendingPath_);
            saved_={rate_,done->writer.clippedSamples,pendingTracks_};
        }
        pendingPath_.clear();
        pendingTracks_={};
        if(done->reason==takeRouting::TakePhase::graphFault) {
            const auto kind=drop_.load(std::memory_order_acquire);
            pendingFaultNotice_=kind==takeRouting::GraphDrop::none;
            notice_=faultNotice(kind);
            return;
        }
        switch(done->writer.status) {
            case takeRecording::TakeStatus::published: notice_=OutputNotice::saved; break;
            case takeRecording::TakeStatus::noFrames: notice_=OutputNotice::noFrames; break;
            case takeRecording::TakeStatus::queueFull: notice_=OutputNotice::queueFull; break;
            case takeRecording::TakeStatus::frameGap: notice_=OutputNotice::frameGap; break;
            case takeRecording::TakeStatus::nonFinite:
            case takeRecording::TakeStatus::invalidBlock: notice_=OutputNotice::invalidAudio; break;
            case takeRecording::TakeStatus::destinationExists: notice_=OutputNotice::targetExists; break;
            default: notice_=OutputNotice::writeFailed; break;
        }
    }
    void publish() noexcept {
        using P=takeRouting::TakePhase;
        const auto state=graph_.phase();
        auto note=notice_;
        if(state==P::awaitingBlock) note=OutputNotice::queued;
        else if(state==P::capturing) note=OutputNotice::recording;
        else if(state==P::stopRequested) note=OutputNotice::stopping;
        else if(state==P::ended) note=OutputNotice::writing;
        std::scoped_lock guard(mail_);
        if(!pathReceipt_.empty()) {
            publishedPath_=std::move(pathReceipt_);
            pathReceipt_.clear();
        }
        if(start_ && start_->epoch!=epoch_) {
            start_.reset();
            // A close before service accepted this start must not resurrect
            // the previous take's success, path, duration or clipping warning.
            if(!epoch_) notice_=note=OutputNotice::captureLost;
        }
        if(stop_!=epoch_) stop_=0;
        if(start_) note=OutputNotice::queued;
        const bool committed=note==OutputNotice::saved;
        view_={epoch_,rate_,maySend(epoch_),state!=P::idle || bool(start_) || pendingFaultNotice_,pairs_,{},{},{},
               note,committed?finalFrames_:0,committed?saved_:SavedSignal{}};
    }

    takeRouting::TakeGraph graph_;
    std::atomic<Id> control_{0},bound_{0},frameDisplay_{0};
    std::atomic<unsigned> monitorMeter_{0},streamMeter_{0};
    std::atomic<takeRouting::GraphDrop> drop_{takeRouting::GraphDrop::none};
    // RT-only while bound; epoch resets the display interval, not file frames.
    bool wasCapturing_{};
    std::uint64_t firstDisplay_{};
    // Worker-owned.
    Id epoch_{};
    unsigned rate_{};
    takeRouting::Pairs pairs_;
    OutputNotice notice_{OutputNotice::unavailable};
    std::uint64_t takeCounter_{},finalFrames_{};
    SavedSignal saved_{};
    takeRecording::Tracks pendingTracks_{};
    std::filesystem::path pendingPath_,pathReceipt_;
    bool pendingFaultNotice_{};
    // UI and worker share only this mailbox; RT never observes it.
    mutable std::mutex mail_;
    std::optional<Start> start_;
    Id stop_{};
    View view_;
    std::filesystem::path publishedPath_;
};

// Concrete JUCE message-thread port. Can be composed beside RackPanel without
// changing it; keep the controller alive longer than the panel. A saved
// project cannot supply or restore a directory, active lease, or output flags.
class RackTakeController final : public TakeOutputPort {
public:
    explicit RackTakeController(RackTakeBridge& owner)
        : owner_(owner), lifetime_(std::make_shared<PickerLifetime>(PickerLifetime{this})) {}
    ~RackTakeController() override {
        lifetime_->controller=nullptr;
        ++pickerGeneration_;
        chooser_.reset();
    }
    [[nodiscard]] TakePanelSnapshot snapshot() const override {
        std::filesystem::path committed;
        const auto v=owner_.view(&committed);
        juce::String destination;
        if(!committed.empty()) {
            const auto bytes=committed.u8string();
            destination=juce::String::fromUTF8(reinterpret_cast<const char*>(bytes.data()),int(bytes.size()));
        }
        return {false,v.ready&&!directory_.empty()&&!pickerOpen_,!v.busy&&!pickerOpen_,v.pairs,v.controls,
                v.monitor,v.stream,v.note,v.frames,v.saved.rate?v.saved.rate:v.rate,
                directory_.empty()?text("请选择保存目录"):label_,v.saved.clippedSamples,
                true,v.ready?v.epoch:0,v.saved.tracks,destination,
                TakeRouteEvidence{v.ready,!directory_.empty(),pickerOpen_}};
    }
    void selectFolder() override {
        if(pickerOpen_ || owner_.view().busy) return;
        const auto epoch=++pickerGeneration_;
        auto weak=std::weak_ptr<PickerLifetime>(lifetime_);
        chooser_=std::make_unique<juce::FileChooser>(text("选择本地录音目录"),lastDirectory_);
        pickerOpen_=true;
        chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
            [weak,epoch](const juce::FileChooser& chooser) {
                if(auto state=weak.lock();state && state->controller)
                    state->controller->selected(epoch,chooser.getResult());
            });
    }
    void record(takeRecording::Tracks tracks,RackTakeBridge::Id checkpointEpoch) override {
        if(pickerOpen_) return;
        const auto v=owner_.view();
        if(v.ready && !directory_.empty() && (!checkpointEpoch || checkpointEpoch==v.epoch))
            (void)owner_.postStart(v.epoch,directory_,tracks,checkpointEpoch!=0);
    }
    void stopRecording() override {
        const auto v=owner_.view();
        if(v.ready) (void)owner_.postStop(v.epoch);
    }
    void updateBuses(takeRouting::DualControls c) override {
        const auto v=owner_.view();
        if(v.ready) (void)owner_.postMix(v.epoch,c);
    }

private:
    struct PickerLifetime { RackTakeController* controller; };
    static juce::String text(const char* v) { return juce::String::fromUTF8(v); }
    void selected(std::uint64_t epoch,const juce::File& choice) {
        if(!pickerOpen_ || pickerGeneration_!=epoch) return;
        pickerOpen_=false;
        if(choice==juce::File{} || owner_.view().busy) return;
        try {
            const auto bytes=choice.getFullPathName().toStdString();
#ifdef _WIN32
            if(bytes.starts_with("\\\\")) return; // UNC / namespace paths not accepted
#endif
            const auto path=std::filesystem::path(std::u8string(bytes.begin(),bytes.end()));
            std::error_code e;
            const auto parent=std::filesystem::canonical(path,e);
            if(e || !parent.is_absolute() || !std::filesystem::is_directory(parent,e) || e) return;
            directory_=parent;
            lastDirectory_=choice;
            label_=choice.getFileName();
            if(label_.isEmpty()) label_=choice.getFullPathName();
        } catch(...) { /* cancellation/invalid destination keeps prior directory */ }
    }
    RackTakeBridge& owner_;
    std::shared_ptr<PickerLifetime> lifetime_;
    std::unique_ptr<juce::FileChooser> chooser_;
    std::filesystem::path directory_;
    juce::File lastDirectory_;
    juce::String label_;
    bool pickerOpen_{};
    std::uint64_t pickerGeneration_{};
};
} // namespace desktop
