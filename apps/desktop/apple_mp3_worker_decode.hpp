#pragma once
// Decode-only adapter for a future supervised helper. Deliberately not
// included by the application. The caller owns exact framing, immutable
// storage, the hard process deadline and the process identity.
#include "apps/desktop/apple_mp3_waveform_candidate.hpp"
#include "core/rack/mp3_preview_worker_wire.hpp"

#if defined(VOXGLEAM_ENABLE_APPLE_MP3_WAVEFORM_CANDIDATE) && VOXGLEAM_ENABLE_APPLE_MP3_WAVEFORM_CANDIDATE
namespace voxgleam::desktop::apple_mp3_worker {
namespace protocol=voxgleam::rack::mp3_worker;
namespace codec=apple_mp3_candidate::detail;

[[nodiscard]] inline std::optional<protocol::Reply> decode(
        std::span<const std::uint8_t> request,
        std::span<const std::uint8_t> exactBytes,
        std::stop_token stop={}) noexcept try {
    const auto job=protocol::decodeRequest(request);
    if(!job || exactBytes.size()!=job->bytes || stop.stop_requested()) return {};
    const codec::Deadline deadline(stop);
    const auto probed=codec::inspect(exactBytes,deadline.stop());
    deadline.checkpoint();
    if(!probed || !codec::coherent(exactBytes,*probed.layout)) return {};
    const auto& layout=*probed.layout;
    rack::BackingPreview preview{};
    codec::convert(exactBytes,layout,deadline,preview);
    deadline.checkpoint();
    auto reply=protocol::encodeReply(job->id,
        {{layout.rate,layout.channels,layout.nominalPcmFrames},preview.left,preview.right});
    if(stop.stop_requested()) return {};
    return reply;
} catch(...) { return {}; }
}
#endif
