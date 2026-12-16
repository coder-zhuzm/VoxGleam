#pragma once
#if defined(_WIN32) && defined(VOXGLEAM_ENABLE_WASAPI_MONITOR_LAB) && \
    defined(VOXGLEAM_ENABLE_WASAPI_SILENT_PROBE) && defined(VOXGLEAM_ENABLE_WASAPI_RENDER_SHADOW) && \
    defined(VOXGLEAM_ENABLE_WINDOWS_LAB_BACKING) && VOXGLEAM_ENABLE_WINDOWS_LAB_BACKING
#define VOXGLEAM_WINDOWS_PAGE_HAS_BACKING 1
#include "core/rack/wasapi_backing_lane.hpp"

namespace desktop::win_monitor_lab {
namespace bed=voxgleam::rack::wasapi::backing;
struct BackingKey {
    std::uint64_t revision{};
    int capture{},playback{};
    unsigned rate{},period{},input{};
    bool operator==(const BackingKey&) const = default;
};
struct BackingOffer {
    BackingKey exact;
    std::filesystem::path file;
    voxgleam::app::SourceRevision version;
    std::shared_ptr<bed::Lane> lane;
};

// The caller is the existing owner worker. This only reads the local WAV
// that was expressly selected, never opens or mutates an audio endpoint.
[[nodiscard]] inline std::shared_ptr<const BackingOffer> prepareBackingOffer(
    const std::filesystem::path& chosen,BackingKey exact,std::stop_token stop) {
    auto preview=voxgleam::rack::readBackingPreview(chosen,stop);
    auto ready=voxgleam::rack::loadPreviewPcm(preview,exact.rate,stop);
    if(!ready || stop.stop_requested()) return {};
    auto lane=bed::Lane::select(*ready,preview.info.revision);
    if(!lane || stop.stop_requested()) return {};
    return std::make_shared<const BackingOffer>(
        BackingOffer{exact,chosen,preview.info.revision,std::move(lane)});
}

// At native handoff, check file/version and route shape again. A stale offer
// cannot degrade to microphone-only audition: caller refuses the start.
[[nodiscard]] inline bool stillCurrent(const BackingOffer& v,BackingKey key,std::stop_token stop) {
    if(stop.stop_requested() || key!=v.exact || !v.lane ||
       v.lane->status().state!=bed::State::selected || !v.lane->status().pcmHeld ||
       v.file.empty() || v.file.native().starts_with(L"\\\\"))
        return false;
    try {
        const voxgleam::app::detail::WavSource file(v.file,stop);
        if(file.info.revision!=v.version) return false;
        file.checkRevision();
        return !stop.stop_requested();
    } catch(...) { return false; }
}
}
#endif
