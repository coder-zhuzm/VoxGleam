#pragma once

#include "core/recording/checkpoint_sha256.hpp"
#include "core/use_case/wav.hpp"
#include <memory>
#include <span>
#include <utility>

namespace voxgleam::app {

// A narrow in-process source for the canonical output of the ordinary dry recorder.
// No path, timestamp, raw byte view, permission, or claim about where the input came from.
class Pcm24Snapshot final {
public:
    struct Revision {
        unsigned sampleRate{};
        std::uint64_t totalFrames{};
        std::size_t packedBytes{};
        std::array<char,64> sha256{};
        bool operator==(const Revision&) const = default;
    };
    using Owner = std::shared_ptr<const Pcm24Snapshot>;
    using Peaks = std::array<float,720>;
    static constexpr std::size_t headerSize=44;
    static constexpr std::size_t maxBytes=headerSize+3u*48000u*maxSelectionSeconds;
    Pcm24Snapshot(const Pcm24Snapshot&)=delete;
    Pcm24Snapshot& operator=(const Pcm24Snapshot&)=delete;

    // On a worker, hand verified/read-only chunks to this single-use builder.
    // Copy-in is required: accepting arbitrary vector&& cannot exclude pre-existing
    // mutable pointers into its storage. It never exposes a pointer to its allocation.
    class Builder final {
    public:
        explicit Builder(std::size_t expectedBytes,std::stop_token stop={})
            : expectedBytes_(expectedBytes) {
            detail::checkpoint(stop);
            if(expectedBytes_<48 || expectedBytes_>maxBytes || expectedBytes_%2)
                throw detail::Invalid("PCM24 snapshot byte count outside bounds");
            bytes_.reserve(expectedBytes_);
        }
        Builder(const Builder&)=delete;
        Builder& operator=(const Builder&)=delete;

        void append(std::span<const unsigned char> input,std::stop_token stop={}) {
            if(closed_) throw detail::Invalid("PCM24 snapshot builder already closed");
            try {
                detail::checkpoint(stop);
                if(input.size()>expectedBytes_-bytes_.size())
                    throw detail::Invalid("PCM24 snapshot exceeds declared size");
                while(!input.empty()) {
                    detail::checkpoint(stop);
                    const auto n=std::min(input.size(),std::size_t{65536});
                    const auto chunk=input.first(n);
                    bytes_.insert(bytes_.end(),chunk.begin(),chunk.end());
                    hash_.update({reinterpret_cast<const char*>(bytes_.data()+bytes_.size()-n),n});
                    input=input.subspan(n);
                }
                detail::checkpoint(stop);
            } catch(...) {
                closed_=true;
                throw;
            }
        }

        [[nodiscard]] Owner seal(std::stop_token stop={}) && {
            if(std::exchange(closed_,true)) throw detail::Invalid("PCM24 snapshot builder already closed");
            detail::checkpoint(stop);
            if(bytes_.size()!=expectedBytes_) throw detail::Invalid("PCM24 snapshot incomplete");
            const auto* b=bytes_.data();
            if(!detail::tag(b,"RIFF") || std::uint64_t(detail::u32(b+4))+8!=bytes_.size() ||
               !detail::tag(b+8,"WAVEfmt ") || detail::u32(b+16)!=16 ||
               detail::u16(b+20)!=1 || detail::u16(b+22)!=1 ||
               detail::u16(b+32)!=3 || detail::u16(b+34)!=24 || !detail::tag(b+36,"data"))
                throw detail::Invalid("not a canonical mono PCM24 snapshot");
            const unsigned rate=detail::u32(b+24);
            const std::uint64_t dataBytes=detail::u32(b+40),pad=dataBytes&1;
            const auto frames=dataBytes/3;
            if((rate!=44100 && rate!=48000) || detail::u32(b+28)!=rate*3 ||
               !frames || frames>std::uint64_t(rate)*maxSelectionSeconds || dataBytes%3 ||
               headerSize+dataBytes+pad!=bytes_.size() || (pad && bytes_.back()!=0))
                throw detail::Invalid("PCM24 snapshot size, rate or padding mismatch");
            Revision revision{rate,frames,bytes_.size(),{}};
            const auto digest=hash_.digest();
            std::copy_n(digest.begin(),revision.sha256.size(),revision.sha256.begin());
            detail::checkpoint(stop);
            return Owner(new Pcm24Snapshot(std::move(bytes_),revision));
        }
    private:
        const std::size_t expectedBytes_;
        std::vector<unsigned char> bytes_;
        recording::recovery::Sha256 hash_;
        bool closed_{};
    };

    [[nodiscard]] const Revision& revision() const noexcept { return revision_; }

    [[nodiscard]] detail::Wav decode(SampleRange range,std::stop_token stop={}) const {
        detail::checkpoint(stop);
        if(!range.frameCount || range.startFrame>=revision_.totalFrames ||
           range.frameCount>revision_.totalFrames-range.startFrame)
            throw detail::Invalid("selection outside PCM24 snapshot");
        detail::Wav result{revision_.sampleRate,24,1,{}};
        result.samples.resize(static_cast<std::size_t>(range.frameCount));
        for(std::uint64_t n=0;n<range.frameCount;++n) {
            if(n%8192==0) detail::checkpoint(stop);
            result.samples[static_cast<std::size_t>(n)]=sample(range.startFrame+n);
        }
        detail::checkpoint(stop);
        return result;
    }

    // Same 720 centered 512-frame window approximation as the current desktop scan.
    [[nodiscard]] Peaks peaks(std::stop_token stop={}) const {
        detail::checkpoint(stop);
        Peaks result{};
        for(std::size_t i=0;i<result.size();++i) {
            detail::checkpoint(stop);
            const auto from=revision_.totalFrames*i/result.size();
            const auto to=revision_.totalFrames*(i+1)/result.size();
            const auto count=std::min<std::uint64_t>(512,to-from);
            const auto first=from+(to-from-count)/2;
            for(std::uint64_t n=0;n<count;++n)
                result[i]=std::max(result[i],std::abs(sample(first+n)));
        }
        detail::checkpoint(stop);
        return result;
    }

private:
    Pcm24Snapshot(std::vector<unsigned char>&& bytes,Revision revision)
        : bytes_(std::move(bytes)),revision_(revision) {}
    [[nodiscard]] float sample(std::uint64_t n) const noexcept {
        const auto* b=bytes_.data()+headerSize+3*n;
        const auto code=std::uint32_t(detail::u16(b)) | (std::uint32_t(b[2])<<16);
        const auto signedCode=static_cast<std::int32_t>(code)-
                              static_cast<std::int32_t>((code&0x800000u)?0x1000000u:0);
        return static_cast<float>(signedCode)/8388608.0f;
    }
    const std::vector<unsigned char> bytes_;
    const Revision revision_;
};

} // namespace voxgleam::app
