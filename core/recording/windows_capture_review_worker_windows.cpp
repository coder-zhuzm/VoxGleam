#include "core/recording/windows_capture_review_worker.hpp"
#if defined(_WIN32) && defined(VOXGLEAM_ENABLE_WINDOWS_REVIEWED_CAPTURE_WORKER) && VOXGLEAM_ENABLE_WINDOWS_REVIEWED_CAPTURE_WORKER
#if !defined(VOXGLEAM_ENABLE_WINDOWS_CAPTURE_REVIEW_LOAN) || !VOXGLEAM_ENABLE_WINDOWS_CAPTURE_REVIEW_LOAN || \
    !defined(VOXGLEAM_ENABLE_WINDOWS_CAPTURE_HANDOFF) || !VOXGLEAM_ENABLE_WINDOWS_CAPTURE_HANDOFF
#error Retained review worker needs the separate native reviewed handoff options
#endif
#include "core/recording/windows_input_handoff_windows.hpp"

namespace voxgleam::recording::windows_capture::review_worker {
namespace {
class WindowsMta final : public Apartment {
public:
    WindowsMta() noexcept: result_(CoInitializeEx(nullptr,COINIT_MULTITHREADED)) {}
    ~WindowsMta() override {
        // The Bridge's dedicated worker retains this MTA until transport
        // owner close. Never uninitialize an unrelated thread/apartment.
        if (thread_==GetCurrentThreadId() && SUCCEEDED(result_)) CoUninitialize();
    }
    bool currentOwnerMta() const noexcept override {
        if (thread_!=GetCurrentThreadId() || FAILED(result_)) return false;
        APTTYPE type{};
        APTTYPEQUALIFIER qualifier{};
        return CoGetApartmentType(&type,&qualifier)==S_OK && type==APTTYPE_MTA;
    }
private:
    const DWORD thread_=GetCurrentThreadId();
    const HRESULT result_;
};
class NativeOperations final : public Operations {
public:
    std::optional<ho::FormatReview> review(const std::shared_ptr<ho::Broker>& broker,
                    Id nonce,ho::ReviewAction action) noexcept override {
        return ho::reviewExactInputFormat(broker,nonce,action);
    }
    std::optional<Issued> take(const std::shared_ptr<ho::Broker>& broker,Id nonce,
                               ho::ReviewAction action,Id ticket,unsigned channel) noexcept override {
        auto out=ho::takeReviewedInputForStart(broker,nonce,action,ticket,channel);
        if (!out) return {};
        return Issued{std::move(out->issuer),std::move(out->proof),std::move(out->port)};
    }
    bool bind(in::Port& port,const Descriptor& d,const in::Control& ctl) noexcept override {
        const auto& f=d.format;
        return in::bindExpectedMix(port,{f.rate,f.channels,f.mask,d.bits,d.bytesPerFrame,
                                         d.authorization,d.catalog,d.incarnation},ctl);
    }
    std::optional<Descriptor> inspected(const in::Port& port) noexcept override {
        const auto d=in::reviewedMixAfterInspect(port);
        if(!d) return {};
        return Descriptor{{d->rate,d->channels,d->channelMask},d->bitsPerSample,d->bytesPerFrame,
                           d->authorizationGeneration,d->catalog,d->incarnation};
    }
};
}
std::unique_ptr<Backend::Worker> enterWindowsMta(
    std::shared_ptr<const Authority> authority,bool enableCandidate) noexcept try {
    if(!enableCandidate || !authority) return {};
    auto apartment=std::make_unique<WindowsMta>();
    if(!apartment->currentOwnerMta()) return {};
    return std::make_unique<Worker>(std::move(apartment),std::make_unique<NativeOperations>(),std::move(authority));
} catch (...) {return {};}
}
#endif
