#pragma once
#ifndef _WIN32
#error This private header requires the Windows SDK
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "core/rack/wasapi_preflight.hpp"
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <mmreg.h>
#include <cstring>

namespace voxgleam::rack::wasapi::inspect_detail {
inline Status failureOf(HRESULT hr) noexcept {
    if (hr==AUDCLNT_E_DEVICE_IN_USE) return Status::busy;
    if (hr==E_ACCESSDENIED) return Status::denied;
    if (hr==AUDCLNT_E_DEVICE_INVALIDATED || hr==HRESULT_FROM_WIN32(ERROR_NOT_FOUND))
        return Status::disconnected;
#ifdef AUDCLNT_E_RESOURCES_INVALIDATED
    if (hr==AUDCLNT_E_RESOURCES_INVALIDATED) return Status::disconnected;
#endif
    if (hr==AUDCLNT_E_UNSUPPORTED_FORMAT) return Status::unsupportedFormat;
    return Status::serviceFailure;
}

// Only read OS-owned, successfully returned WAVEFORMATEX structures, never
// an unbounded byte stream. Unknown subformats and ambiguous channel maps
// are rejected. For plain mono/stereo IEEE float use the conventional order.
struct SharedFormat {
    unsigned rate{},channels{},mask{};
    bool operator==(const SharedFormat&) const = default;
};
inline std::optional<SharedFormat> normalize(const WAVEFORMATEX& f) noexcept {
    if (f.nChannels==0 || f.nChannels>32 || f.wBitsPerSample!=32 ||
        f.nBlockAlign!=f.nChannels*4 || !f.nSamplesPerSec ||
        static_cast<std::uint64_t>(f.nSamplesPerSec)*f.nBlockAlign!=f.nAvgBytesPerSec) return {};
    if (f.wFormatTag==WAVE_FORMAT_IEEE_FLOAT && f.cbSize==0 && f.nChannels<=2)
        return SharedFormat{f.nSamplesPerSec,f.nChannels,f.nChannels==1?4u:3u};
    if (f.wFormatTag!=WAVE_FORMAT_EXTENSIBLE ||
        f.cbSize!=sizeof(WAVEFORMATEXTENSIBLE)-sizeof(WAVEFORMATEX)) return {};
    WAVEFORMATEXTENSIBLE ext{};
    std::memcpy(&ext,&f,sizeof(ext));
    // KSDATAFORMAT_SUBTYPE_IEEE_FLOAT. Avoid an extra GUID import dependency.
    constexpr GUID fp32{WAVE_FORMAT_IEEE_FLOAT,0,0x10,{0x80,0,0,0xaa,0,0x38,0x9b,0x71}};
    if (!IsEqualGUID(ext.SubFormat,fp32) || ext.Samples.wValidBitsPerSample!=32 ||
        !ext.dwChannelMask || (ext.dwChannelMask&~0x3ffffu) ||
        std::popcount(static_cast<unsigned>(ext.dwChannelMask))!=f.nChannels) return {};
    return SharedFormat{f.nSamplesPerSec,f.nChannels,ext.dwChannelMask};
}
} // namespace voxgleam::rack::wasapi::inspect_detail
