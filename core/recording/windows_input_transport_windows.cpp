#include "core/recording/windows_input_transport_windows.hpp"
#if defined(_WIN32) && defined(VOXGLEAM_ENABLE_WINDOWS_INPUT_TRANSPORT) && VOXGLEAM_ENABLE_WINDOWS_INPUT_TRANSPORT

namespace voxgleam::recording::windows_input_transport {
namespace {
struct CaptureRelease {void operator()(IAudioCaptureClient* x) const noexcept {if (x) x->Release();}};
struct FormatFree {void operator()(WAVEFORMATEX* x) const noexcept {CoTaskMemFree(x);}};
using NativeMix=std::unique_ptr<WAVEFORMATEX,FormatFree>;
[[nodiscard]] bool activeMta() noexcept {
    APTTYPE type{};
    APTTYPEQUALIFIER qualifier{};
    return CoGetApartmentType(&type,&qualifier)==S_OK && type==APTTYPE_MTA;
}
struct HandleClose {void operator()(void* x) const noexcept {if (x) CloseHandle(x);}};
struct EventHandle : std::unique_ptr<void,HandleClose> {
    using std::unique_ptr<void,HandleClose>::unique_ptr;
};
[[nodiscard]] Traffic error(HRESULT hr) noexcept {
    if (hr==E_ACCESSDENIED) return Traffic::denied;
    if (hr==AUDCLNT_E_DEVICE_INVALIDATED ||
        hr==HRESULT_FROM_WIN32(ERROR_DEVICE_NOT_CONNECTED) || hr==HRESULT_FROM_WIN32(ERROR_NOT_FOUND))
        return Traffic::deviceLost;
#ifdef AUDCLNT_E_RESOURCES_INVALIDATED
    if (hr==AUDCLNT_E_RESOURCES_INVALIDATED) return Traffic::deviceLost;
#endif
    return Traffic::faulty;
}

class Driver final : public Port {
public:
    Driver(ExactClient client,act::Target t,AuthorizedIdentity a,const std::atomic<wf::Access>& access)
        :target_(std::move(t)),trusted_(a),access_(access),client_(std::move(client)) {
        // The scoped Target owns the verified immutable path, not the
        // caller's transient wstring_view in AuthorizedIdentity.
        trusted_.exactInterface={};
    }
    [[nodiscard]] AuthorizedIdentity identity() const noexcept override {
        auto out=trusted_;
        if (onOwnerThread()) out.exactInterface=target_.pathForActivation();
        return out; // liveness survives Close for the final publication guard
    }
    [[nodiscard]] wf::Access permission() const noexcept override {
        return onOwnerThread()?access_.load(std::memory_order_acquire):wf::Access::unknown;
    }
    [[nodiscard]] bool bind(const ReviewedMixDescriptor& descriptor,const Control& controls) noexcept {
        if (!onOwnerThread()) return false;
        if (reviewBound_ || inspected_ || !authorized() || !client_ || !activeMta() ||
            controls.revoked() || controls.stopping() ||
            descriptor.authorizationGeneration!=trusted_.authorization || descriptor.catalog!=trusted_.catalog ||
            descriptor.incarnation!=trusted_.incarnation ||
            (descriptor.rate!=44100 && descriptor.rate!=48000) ||
            !descriptor.channels || descriptor.channels>32 ||
            descriptor.bitsPerSample!=32 || descriptor.bytesPerFrame!=descriptor.channels*sizeof(float) ||
            !descriptor.channelMask || (descriptor.channelMask&~0x3ffffu) ||
            static_cast<unsigned>(std::popcount(descriptor.channelMask))!=descriptor.channels) {
            reviewBound_=reviewFailed_=true;
            snapshot_.reset();
            return false;
        }
        reviewBound_=true;
        expected_=descriptor;
        controls_=&controls;
        return true;
    }
    [[nodiscard]] std::optional<VerifiedMixSnapshot> snapshot() const noexcept {
        // Never re-enter the client from an inspector or from the UI.
        if (!onOwnerThread() || !reviewBound_ || reviewStatus()!=Traffic::ready) return {};
        return snapshot_;
    }
    [[nodiscard]] wf::NativeFormat inspect() noexcept override {
        if (!onOwnerThread()) return {};
        inspected_=true;
        if (reviewBound_) {
            if (initializeTried_) return {};
            snapshot_.reset();
            NativeMix fresh;
            ReviewedMixDescriptor observed;
            if (readReviewedMix(fresh,observed)!=Traffic::ready) {
                reviewFailed_=true;
                format_={};
                return {};
            }
            // The compared descriptor was normalized from this very buffer;
            // only the public metadata is retained. Prepare has to re-read.
            format_={observed.rate,observed.channels,observed.bytesPerFrame,true};
            snapshot_=VerifiedMixSnapshot{observed,MixCheckpoint::inspected};
            return format_;
        }
        if (!authorized() || !client_ || initialized_) return {};
        WAVEFORMATEX* raw{};
        const auto hr=client_->GetMixFormat(&raw);
        mix_.reset(raw);
        if (FAILED(hr) || !mix_) return {};
        format_=wf::captureFormat(*mix_);
        return format_;
    }
    [[nodiscard]] Traffic prepare() noexcept override {
        if (!onOwnerThread()) return Traffic::denied;
        ReviewedMixDescriptor verifiedForInitialize;
        if (reviewBound_) {
            if (const auto still=reviewStatus();still!=Traffic::ready) return failReview(still);
            if (initializeTried_ || initialized_ || !snapshot_ || snapshot_->checkpoint!=MixCheckpoint::inspected)
                return failReview(Traffic::faulty);
            NativeMix fresh;
            if (const auto checked=readReviewedMix(fresh,verifiedForInitialize);checked!=Traffic::ready)
                return failReview(checked);
            // This exact fresh Windows buffer is what Initialize consumes.
            // Never pass the old Inspect snapshot/debug copy or negotiate a
            // replacement format. The audio engine can still change later.
            mix_=std::move(fresh);
            if (const auto still=reviewStatus();still!=Traffic::ready) return failReview(still);
            initializeTried_=true;
        } else {
            if (!authorized()) return Traffic::denied;
            if (!client_ || !format_.sharedFloat32 || initialized_ || !mix_) return Traffic::faulty;
        }
        // Capture-only client returned by the exact prior activation. No
        // LOOPBACK, auto-conversion, default fallback, render client or DSP.
        auto hr=client_->Initialize(AUDCLNT_SHAREMODE_SHARED,AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                                     0,0,mix_.get(),nullptr);
        if (hr!=S_OK) return reviewBound_?failReview(error(hr)):error(hr);
        initialized_=true;
        if (reviewBound_) {
            if (const auto still=reviewStatus();still!=Traffic::ready) return failReview(still);
            snapshot_=VerifiedMixSnapshot{verifiedForInitialize,MixCheckpoint::initialized};
        }
        signal_.reset(CreateEventW(nullptr,FALSE,FALSE,nullptr));
        if (!signal_) return Traffic::faulty;
        hr=client_->SetEventHandle(signal_.get());
        if (hr!=S_OK) return error(hr);
        void* raw{};
        hr=client_->GetService(__uuidof(IAudioCaptureClient),&raw);
        capture_.reset(static_cast<IAudioCaptureClient*>(raw));
        // Passing a render client cannot provide this service or start.
        if (hr!=S_OK || !capture_) return error(hr);
        if (reviewBound_) return reviewStatus();
        return authorized()?Traffic::ready:Traffic::denied;
    }
    [[nodiscard]] Traffic start() noexcept override {
        if (!authorized()) return Traffic::denied;
        if (reviewBound_) if (const auto still=reviewStatus();still!=Traffic::ready) return still;
        if (!capture_ || !signal_ || !client_ || !initialized_ || startAttempted_)
            return Traffic::faulty;
        startAttempted_=true;
        const auto hr=client_->Start();
        started_=hr==S_OK;
        return started_?Traffic::ready:error(hr);
    }
    [[nodiscard]] Traffic wait() noexcept override {
        if (!authorized()) return Traffic::denied;
        if (!started_ || !signal_ || acquired_) return Traffic::faulty;
        const auto w=WaitForSingleObject(signal_.get(),20);
        return w==WAIT_OBJECT_0?Traffic::ready:w==WAIT_TIMEOUT?Traffic::idle:Traffic::faulty;
    }
    [[nodiscard]] Traffic packet(wf::PacketView& out) noexcept override {
        if (!authorized()) return Traffic::denied;
        if (!started_ || !capture_ || acquired_) return Traffic::faulty;
        UINT32 next{};
        auto hr=capture_->GetNextPacketSize(&next);
        if (hr!=S_OK) return error(hr);
        if (!next) return Traffic::idle;
        BYTE* data{};
        UINT32 frames{};
        DWORD flags{};
        UINT64 first{},qpc{};
        hr=capture_->GetBuffer(&data,&frames,&flags,&first,&qpc);
        if (hr==AUDCLNT_S_BUFFER_EMPTY) return Traffic::idle;
        if (hr!=S_OK) return error(hr);
        acquired_=true;
        acquiredFrames_=frames;
        out=wf::borrowPacket(data,frames,flags,first,format_);
        // The authoritative device sample stamp is also checked by Take
        // for adjacency. No QPC means the timestamp was not trustworthy.
        if (!qpc || (previousQpc_ && qpc<=previousQpc_)) out.positionKnown=false;
        previousQpc_=qpc;
        if (frames!=next) {out.discontinuity=true; out.interleaved={};}
        return Traffic::packet; // transport balances even unusable native packets
    }
    [[nodiscard]] bool release() noexcept override {
        if (!onOwnerThread() || !capture_ || !acquired_) return false;
        if (capture_->ReleaseBuffer(acquiredFrames_)!=S_OK) return false;
        acquired_=false;
        acquiredFrames_=0;
        return true;
    }
    [[nodiscard]] raw::Drain closeAndDrain() noexcept override {
        if (!onOwnerThread() || acquired_) return raw::Drain::unknown;
        if (client_ && initialized_) {
            // Stop first, then Reset on the same owner. S_FALSE is a
            // documented success for already stopped / already reset.
            if (startAttempted_) {
                const auto stopped=client_->Stop();
                if (stopped!=S_OK && stopped!=S_FALSE) return raw::Drain::unknown;
                started_=false;
            }
            const auto reset=client_->Reset();
            if (reset!=S_OK && reset!=S_FALSE) return raw::Drain::unknown;
        }
        // There are no driver callbacks, registrations or additional I/O
        // producers. The one polling owner releases both services before
        // the OS event. The caller must not hold other native references.
        capture_.reset();
        client_.reset();
        signal_.reset();
        mix_.reset();
        snapshot_.reset();
        return raw::Drain::closedAndDrained;
    }

private:
    [[nodiscard]] bool onOwnerThread() const noexcept {return ownerThread_==GetCurrentThreadId();}
    [[nodiscard]] bool authorized() const noexcept {
        return onOwnerThread() && target_.active() && trusted_.captureOnly && trusted_.fromExactActivation &&
               permission()==wf::Access::allowed;
    }
    [[nodiscard]] Traffic reviewStatus() const noexcept {
        if (!onOwnerThread() || !activeMta() || reviewFailed_ || !expected_ || !controls_ || !client_)
            return Traffic::faulty;
        if (!target_.active()) return Traffic::deviceLost;
        if (!authorized() || controls_->revoked() || controls_->stopping()) return Traffic::denied;
        return Traffic::ready;
    }
    [[nodiscard]] Traffic failReview(Traffic why) noexcept {
        reviewFailed_=true;
        snapshot_.reset();
        if (!initialized_) mix_.reset();
        return why;
    }
    [[nodiscard]] Traffic readReviewedMix(NativeMix& fresh,ReviewedMixDescriptor& observed) noexcept {
        if (const auto still=reviewStatus();still!=Traffic::ready) return still;
        WAVEFORMATEX* fromOs{};
        const auto hr=client_->GetMixFormat(&fromOs);
        fresh.reset(fromOs);
        if (const auto still=reviewStatus();still!=Traffic::ready) return still;
        if (hr!=S_OK || !fresh) return error(hr);
        const auto shape=rack::wasapi::inspect_detail::normalize(*fresh);
        if (!shape) return Traffic::faulty;
        const ReviewedMixDescriptor actual{shape->rate,shape->channels,shape->mask,
            fresh->wBitsPerSample,fresh->nBlockAlign,trusted_.authorization,trusted_.catalog,trusted_.incarnation};
        if (actual!=*expected_) return Traffic::faulty;
        observed=actual;
        return Traffic::ready;
    }
    const DWORD ownerThread_=GetCurrentThreadId();
    const act::Target target_;
    AuthorizedIdentity trusted_;
    const std::atomic<wf::Access>& access_;
    EventHandle signal_; // destroyed after client/services even on unwinding
    ExactClient client_;
    std::unique_ptr<IAudioCaptureClient,CaptureRelease> capture_;
    NativeMix mix_;
    wf::NativeFormat format_;
    const Control* controls_{};
    std::optional<ReviewedMixDescriptor> expected_;
    std::optional<VerifiedMixSnapshot> snapshot_;
    bool reviewBound_{},reviewFailed_{},inspected_{},initializeTried_{};
    bool initialized_{},startAttempted_{},started_{},acquired_{};
    UINT32 acquiredFrames_{};
    UINT64 previousQpc_{};
};
}

std::unique_ptr<Port> adoptAuthorizedClient(ExactClient client,act::Target target,AuthorizedIdentity trusted,
                                          const std::atomic<wf::Access>& livePermission) {
    const auto path=target.pathForActivation();
    if (!client || path.empty() || path!=trusted.exactInterface || !trusted.authorization ||
        !trusted.incarnation || !trusted.catalog || !trusted.captureOnly || !trusted.fromExactActivation ||
        livePermission.load(std::memory_order_acquire)!=wf::Access::allowed)
        return {};
    return std::make_unique<Driver>(std::move(client),std::move(target),trusted,livePermission);
}
bool bindExpectedMix(Port& port,const ReviewedMixDescriptor& exact,const Control& controls) noexcept {
    auto* native=dynamic_cast<Driver*>(&port);
    return native && native->bind(exact,controls);
}
std::optional<VerifiedMixSnapshot> verifiedMixSnapshot(const Port& port) noexcept {
    const auto* native=dynamic_cast<const Driver*>(&port);
    return native?native->snapshot():std::nullopt;
}
std::optional<ReviewedMixDescriptor> reviewedMixAfterInspect(const Port& port) noexcept {
    const auto last=verifiedMixSnapshot(port);
    if (!last || last->checkpoint!=MixCheckpoint::inspected) return {};
    return last->descriptor;
}

}
#endif
