#pragma once
#include "core/rack/backing.hpp"
#include "core/use_case/wav.hpp"

namespace voxgleam::rack {
inline constexpr std::size_t backingPreviewBins=640;
struct Envelope { float low{},high{}; };
struct BackingPreview {
    std::filesystem::path source;
    app::SourceInfo info;
    std::array<Envelope,backingPreviewBins> left{},right{};
};

// Only a filesystem reader; no transport, endpoint, or device sample rate.
// Chunked staging reuses the rack's finite stereo/mono-copy policy and keeps
// preview memory flat even for the full five-minute accepted recording.
[[nodiscard]] inline BackingPreview readBackingPreview(const std::filesystem::path& source,
                                                       std::stop_token stop={}) {
    namespace dd=app::detail;
    dd::checkpoint(stop);
    auto ext=source.extension().string();
    for(auto& c:ext) if(c>='A'&&c<='Z') c=static_cast<char>(c+('a'-'A'));
    if(ext!=".wav") throw dd::Invalid("backing must be a WAV file");
#ifdef _WIN32
    if(source.native().starts_with(L"\\\\"))
        throw dd::Invalid("select a WAV on a local drive");
#endif
    dd::WavSource wav(source,stop);
    const auto& info=wav.info;
    if(info.totalFrames>300ULL*info.sampleRate || info.totalFrames>backingLimitFrames)
        throw dd::Invalid("backing exceeds 5 minutes");
    BackingPreview preview{source,info};
    constexpr std::uint64_t chunk=8192; // safely inside D1's per-decode 30s bound
    for(std::uint64_t start=0;start<info.totalFrames;start+=chunk) {
        dd::checkpoint(stop);
        const auto count=std::min(chunk,info.totalFrames-start);
        const auto left=wav.decode({start,count},stop,0u);
        auto right=info.channels==2 ? wav.decode({start,count},stop,1u).samples : std::vector<float>{};
        const auto staged=prepareBacking(left.samples,right,info.sampleRate,info.sampleRate,stop);
        dd::checkpoint(stop);
        if(!staged || staged->left.size()!=count || staged->right.size()!=count)
            throw dd::Invalid("could not stage backing");
        const auto add=[](Envelope& e,float x) {
            e.low=std::min(e.low,x); e.high=std::max(e.high,x);
        };
        for(std::size_t i=0;i<staged->left.size();++i) {
            const auto bin=static_cast<std::size_t>((start+i)*backingPreviewBins/info.totalFrames);
            add(preview.left[bin],staged->left[i]); add(preview.right[bin],staged->right[i]);
        }
    }
    dd::checkpoint(stop);
    wav.checkRevision();
    return preview;
}
}
