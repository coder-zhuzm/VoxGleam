#pragma once
#include "core/rack/backing_preview.hpp"
#include "apple_backing_preview.hpp"
#include "backing_vorbis_preview.hpp"
#include <juce_audio_formats/juce_audio_formats.h>
#include <limits>
#include <memory>

namespace voxgleam::desktop {

// This adapter only produces waveform metadata for the file explicitly picked
// in the workbench. It never grants the separate WAV-only playback lease.
inline juce::String backingPickerPattern() {
    juce::String pattern="*.wav;*.aif;*.aiff";
#if JUCE_USE_FLAC
    pattern+=";*.flac";
#endif
    if (appleAacPreviewAvailable) pattern+=";*.m4a;*.aac";
#if defined(VOXGLEAM_ENABLE_VORBIS_BACKING_PREVIEW) && VOXGLEAM_ENABLE_VORBIS_BACKING_PREVIEW
    pattern+=";*.ogg";
#endif
    return pattern;
}

inline rack::BackingPreview readDesktopBackingPreview(const std::filesystem::path& path,
                                                        std::stop_token stop={}) {
    namespace fs=std::filesystem;
    namespace dd=app::detail;
    dd::checkpoint(stop);
    auto ext=path.extension().string();
    for (auto& c:ext) if (c>='A'&&c<='Z') c=static_cast<char>(c+('a'-'A'));
    if (ext==".wav") return rack::readBackingPreview(path,stop);
    if (isAppleAacPreviewPath(path)) return readAppleAacPreview(path,stop);
    const bool aiff=ext==".aiff" || ext==".aif";
#if JUCE_USE_FLAC
    const bool flac=ext==".flac";
#else
    const bool flac=false;
#endif
#if defined(VOXGLEAM_ENABLE_VORBIS_BACKING_PREVIEW) && VOXGLEAM_ENABLE_VORBIS_BACKING_PREVIEW
    const bool vorbis=ext==".ogg";
#else
    const bool vorbis=false;
#endif
    if (!aiff && !flac && !vorbis) throw dd::Invalid("unsupported backing preview format");

    // Reject UNC and device namespace paths before touching metadata, and
    // again after resolving the alias. There is no URL/network decoder.
    const auto eligible=[](const fs::path& value) {
#ifdef _WIN32
        const auto name=value.native();
        return value.is_absolute() && !name.starts_with(L"\\\\") && !name.starts_with(L"//");
#else
        return value.is_absolute();
#endif
    };
    if (!eligible(path)) throw dd::Invalid("choose a regular local backing file");
    std::error_code error;
    const auto resolved=fs::canonical(path,error);
    if (error || !eligible(resolved)) throw dd::Invalid("backing path unavailable");
    const auto initial=dd::metadata(resolved);
    constexpr std::uintmax_t byteCap=160ULL*1024*1024;
    if (initial.fileBytes<12 || initial.fileBytes>byteCap) throw dd::Invalid("backing file size outside preview limits");
    dd::checkpoint(stop);

#ifdef _WIN32
    const juce::File file(juce::String(resolved.native().c_str()));
#else
    const juce::File file(juce::String::fromUTF8(resolved.native().c_str()));
#endif
    auto stream=file.createInputStream();
    if (!stream || !stream->openedOk()) throw dd::Invalid("could not read backing file");
    const auto unchanged=[&] {
        dd::checkpoint(stop);
        if (fs::canonical(path,error)!=resolved || error || initial!=dd::metadata(resolved))
            throw dd::Invalid("backing source changed during preview");
    };
#if defined(VOXGLEAM_ENABLE_VORBIS_BACKING_PREVIEW) && VOXGLEAM_ENABLE_VORBIS_BACKING_PREVIEW
    if (vorbis) {
        auto preview=vorbis_preview_detail::read(path,initial,*stream,stop);
        unchanged();
        return preview;
    }
#endif
    std::unique_ptr<juce::AudioFormatReader> decoder;
    if (aiff) {
        juce::AiffAudioFormat format;
        decoder.reset(format.createReaderFor(stream.release(),true));
#if JUCE_USE_FLAC
    } else if (flac) {
        juce::FlacAudioFormat format;
        decoder.reset(format.createReaderFor(stream.release(),true));
#endif
    }
    if (!decoder || (decoder->sampleRate!=44100.0 && decoder->sampleRate!=48000.0) ||
        decoder->lengthInSamples<=0 || (decoder->numChannels!=1 && decoder->numChannels!=2) ||
        decoder->bitsPerSample==0 || decoder->bitsPerSample>32)
        throw dd::Invalid("expected mono/stereo 44.1 or 48 kHz backing");
    const auto rate=static_cast<unsigned>(decoder->sampleRate);
    const auto frames=static_cast<std::uint64_t>(decoder->lengthInSamples);
    if (frames>300ULL*rate || frames>rack::backingLimitFrames) throw dd::Invalid("backing exceeds five minutes");

    auto revision=initial;
    revision.sampleRate=rate; revision.totalFrames=frames; revision.channels=decoder->numChannels;
    revision.bits=decoder->bitsPerSample; revision.format=aiff?0x41494646u:0x664c6143u;
    rack::BackingPreview preview{path,{rate,revision.bits,revision.format,revision.channels,frames,revision}};
    constexpr int block=4096;
    juce::AudioBuffer<float> scratch(static_cast<int>(revision.channels),block);
    for (std::uint64_t start=0;start<frames;start+=block) {
        dd::checkpoint(stop);
        const auto count=static_cast<int>(std::min<std::uint64_t>(block,frames-start));
        if (!decoder->read(&scratch,0,count,static_cast<juce::int64>(start),true,revision.channels==2))
            throw dd::Invalid("backing decode failed");
        const auto* l=scratch.getReadPointer(0);
        const auto* r=revision.channels==2?scratch.getReadPointer(1):l;
        const auto include=[](rack::Envelope& e,float v) {
            if (std::isfinite(v)) {
                e.low=std::min(e.low,v);
                e.high=std::max(e.high,v);
            }
        };
        for (int i=0;i<count;++i) {
            const auto bin=static_cast<std::size_t>((start+static_cast<unsigned>(i))*rack::backingPreviewBins/frames);
            include(preview.left[bin],l[i]); include(preview.right[bin],r[i]);
        }
    }
    unchanged();
    return preview;
}

}
