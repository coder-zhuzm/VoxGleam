#include "core/recording/windows_capture_format_probe_windows.hpp"
#if defined(_WIN32) && defined(VOXGLEAM_ENABLE_WINDOWS_CAPTURE_FORMAT_PROBE) && VOXGLEAM_ENABLE_WINDOWS_CAPTURE_FORMAT_PROBE

namespace voxgleam::recording::windows_capture_format {
namespace {
bool activeMta() noexcept {
    APTTYPE t{};
    APTTYPEQUALIFIER q{};
    return CoGetApartmentType(&t,&q)==S_OK && t==APTTYPE_MTA;
}
struct FormatFree {
    void operator()(WAVEFORMATEX* fmt) const noexcept {CoTaskMemFree(fmt);}
};
class ExactMixReader final : public Port {
public:
    ExactMixReader(RetainedOwner& owner,IAudioClient* pinned) noexcept: owner_(owner),pinned_(pinned) {}
    Current current() const noexcept override {
        return local() && owner_.exactUninitializedClient()==pinned_?owner_.inspectBinding():Current{};
    }
    std::optional<Mix> readMixFormat() noexcept override {
        if(!local()) return {};
        const auto before=owner_.inspectBinding();
        if(!before.retainedExactCapture || !before.uninitialized || !before.clientGeneration) return {};
        // No activation, default lookup, prompt, initialization, Start or
        // audio buffer call. The authority must already hold this same client.
        auto* const ptr=owner_.exactUninitializedClient();
        if(ptr!=pinned_) return {};
        WAVEFORMATEX* raw{};
        const auto hr=ptr->GetMixFormat(&raw);
        const std::unique_ptr<WAVEFORMATEX,FormatFree> body(raw);
        const auto after=owner_.inspectBinding();
        if(hr!=S_OK || !body || !after.retainedExactCapture || !after.uninitialized ||
           before.clientGeneration!=after.clientGeneration ||
           owner_.exactUninitializedClient()!=ptr) return {};
        const auto accepted=rack::wasapi::inspect_detail::normalize(*body);
        if(!accepted) return Mix{};  // explicit format rejection, not grant or unknown metadata
        return Mix{accepted->rate,accepted->channels,body->nBlockAlign,body->wBitsPerSample,
                   accepted->mask,Sample::float32};
    }
private:
    bool local() const noexcept {return thread_==GetCurrentThreadId() && activeMta();}
    RetainedOwner& owner_;
    IAudioClient* const pinned_; // compare pointer, never retain across release
    const DWORD thread_=GetCurrentThreadId();
};
}
std::unique_ptr<Port> makeWindowsFormatReader(RetainedOwner& owned) {
    if(!activeMta()) return {};
    const auto facts=owned.inspectBinding();
    auto* const same=owned.exactUninitializedClient();
    if(!facts.retainedExactCapture || !facts.uninitialized || !facts.clientGeneration || !same)
        return {};
    return std::make_unique<ExactMixReader>(owned,same);
}
}
#endif
