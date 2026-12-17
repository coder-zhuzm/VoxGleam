#pragma once
#include "core/recording/wasapi_raw_input.hpp"
#include "core/rack/wasapi_format_windows.hpp"

namespace voxgleam::recording::wasapi_raw {
// Only when the owner has genuinely negotiated exactly this unconverted
// Float32 capture format and checked the selected endpoint after opening.
// Bytes are still interleaved; PlanarPacket performs only de-interleaving.
[[nodiscard]] inline NativeFormat captureFormat(const WAVEFORMATEX& actual) noexcept {
    const auto fmt=rack::wasapi::inspect_detail::normalize(actual);
    if (!fmt || (fmt->rate!=44100 && fmt->rate!=48000)) return {};
    return {fmt->rate,fmt->channels,actual.nBlockAlign,true};
}

// Only for successful IAudioCaptureClient::GetBuffer results; even rejected
// packets require ReleaseBuffer(n). Construct no span from a silent/unknown
// pointer or a packet outside the bounded input-only scratch budget.
[[nodiscard]] inline PacketView borrowPacket(const BYTE* data,UINT32 frames,DWORD flags,
                                             UINT64 devicePosition,const NativeFormat& format) noexcept {
    constexpr DWORD allowed=AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY |
                            AUDCLNT_BUFFERFLAGS_SILENT | AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR;
    const bool silent=(flags&AUDCLNT_BUFFERFLAGS_SILENT)!=0;
    const bool timeKnown=(flags&AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR)==0;
    const bool gap=(flags&AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY)!=0 || (flags&~allowed)!=0;
    const auto n=std::size_t(frames);
    const bool shape=n && n<=StemTake::maxFrames && format.sharedFloat32 && format.channels &&
        format.channels<=32 && format.bytesPerFrame==format.channels*sizeof(float);
    std::span<const std::byte> bytes;
    if (data && shape && !silent && timeKnown && !gap)
        bytes={reinterpret_cast<const std::byte*>(data),n*format.bytesPerFrame};
    return {bytes,frames,devicePosition,timeKnown,gap,silent};
}
}
