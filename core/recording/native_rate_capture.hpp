#pragma once

#include "core/use_case/wav.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <ostream>
#include <span>
#include <utility>
#include <vector>

namespace voxgleam::recording::native_rate_capture {

using Id=std::uint64_t;
using Samples=std::span<const float>;
inline constexpr char filename[]="capture-native.wav";

// Separate from the 44.1/48 kHz raw.wav and Analysis formats.
// Exact negotiated rate only, not a rounded number from a device label.
[[nodiscard]] constexpr bool supports(unsigned hz) noexcept {
    return hz==8000 || hz==16000 || hz==24000 || hz==32000;
}
[[nodiscard]] constexpr std::optional<unsigned> exactRate(double hz) noexcept {
    for (const auto rate:{8000u,16000u,24000u,32000u})
        if (hz==static_cast<double>(rate)) return rate;
    return {};
}

struct Source {
    Id input{}, incarnation{}, catalog{};
    unsigned sampleRate{}, inputChannels{}, selectedChannel{};
    friend bool operator==(const Source&,const Source&)=default;
};
struct Observation {
    Source source;
    bool available{}, existingSystemPermission{}, nativePlanarFloat32{};
};
struct Block {
    Id lease{};
    Source source;
    std::uint64_t firstFrame{};
    std::span<const Samples> channels;
    bool sourceClockKnown{}, discontinuity{};
};
enum class Shutdown { unknown, streamAndCallbacksClosedAndEventsDrained };
struct CloseProof {
    Id lease{};
    Observation current;
    std::uint64_t exclusiveEnd{};
    bool explicitlyStopped{};
    Shutdown shutdown{Shutdown::unknown};
};
struct PublicationProof {
    Id lease{}, destinationRevision{};
    Observation current;
    bool exactDestinationCurrent{};
};
enum class State {
    unarmed, accumulating, completed, cancelled, revoked, wrongSource,
    invalidBlock, frameGap, nonFinite, limit, noFrames, memoryFailure
};
enum class Feed { ignored, accepted, rejected };

struct Format {
    unsigned sampleRate{}, storedChannels{1}, bitsPerSample{24}, selectedInputChannel{};
    std::uint64_t firstFrame{}, exclusiveEnd{}, frames{}, clippedSamples{};
};

class Writer;
class ClosedTake final {
public:
    ClosedTake(const ClosedTake&)=delete;
    ClosedTake& operator=(const ClosedTake&)=delete;
    ClosedTake(ClosedTake&& other) noexcept
        : lease_(std::exchange(other.lease_,0)),destinationRevision_(other.destinationRevision_),
          source_(other.source_),format_(other.format_),pcm_(std::move(other.pcm_)) {}
    ClosedTake& operator=(ClosedTake&&)=delete;

    [[nodiscard]] Format format() const noexcept { return format_; }

    // Check before staging and again at commit on this serialized owner.
    // Ignore old lease callbacks; a fault on this lease is permanent even
    // when permission is later restored. Forward real invalidation via revoke.
    [[nodiscard]] bool canPublish(const PublicationProof& proof) noexcept {
        if (!lease_ || pcm_.empty() || proof.lease!=lease_) return false;
        if (proof.destinationRevision==destinationRevision_ && proof.exactDestinationCurrent &&
            proof.current.source==source_ && proof.current.available &&
            proof.current.existingSystemPermission && proof.current.nativePlanarFloat32) return true;
        revoke(proof.lease);
        return false;
    }
    void revoke(Id lease) noexcept {
        if (lease && lease==lease_) {
            lease_=0;
            std::vector<char>{}.swap(pcm_);
        }
    }

    // Write to a transaction stream, NOT a final file. The future host must
    // hold an exact chooser-directory capability and revalidate it at atomic
    // no-replace commit. This core takes no path, I/O authority or OS handles.
    // A false result (including a partial stream write) must never publish.
    [[nodiscard]] bool writeWav(std::ostream& out,const PublicationProof& proof) noexcept {
        if (!canPublish(proof) || pcm_.size()%3 || pcm_.size()/3!=format_.frames) return false;
        try {
            using app::detail::integer;
            const auto bytes=static_cast<std::uint32_t>(pcm_.size());
            out.write("RIFF",4); integer(out,36u+bytes+(bytes&1u),4);
            out.write("WAVEfmt ",8); integer(out,16,4); integer(out,1,2); integer(out,1,2);
            integer(out,format_.sampleRate,4); integer(out,format_.sampleRate*3u,4);
            integer(out,3,2); integer(out,24,2);
            out.write("data",4); integer(out,bytes,4);
            out.write(pcm_.data(),static_cast<std::streamsize>(pcm_.size()));
            if (bytes&1u) out.put('\0');
            return static_cast<bool>(out);
        } catch (...) { return false; }
    }

private:
    friend class Writer;
    ClosedTake(Id lease,Id destinationRevision,Source source,Format format,std::vector<char>&& pcm) noexcept
        : lease_(lease),destinationRevision_(destinationRevision),source_(source),format_(format),pcm_(std::move(pcm)) {}
    Id lease_,destinationRevision_;
    Source source_;
    Format format_;
    std::vector<char> pcm_;
};

// Prototype: one serialized off-audio-thread owner consuming validated copies.
// Capture, permission, source, exclusive input lease and actual close/drain
// belong to the adapter. No automatic stop, reopen, resampling or DSP.
// The bounded packed memory is not a long-session recorder or a recovery log.
class Writer final {
public:
    static constexpr unsigned maxSeconds=120;
    static constexpr std::size_t maxBlockFrames=8192;

    // destinationRevision is an opaque explicit chooser proof, not a path.
    Writer(Id lease,Id destinationRevision,const Source& requested,const Observation& verified,
           bool explicitStart,bool exclusiveInputLease) noexcept
        : lease_(lease),destinationRevision_(destinationRevision),source_(requested) {
        if (lease && destinationRevision && explicitStart && exclusiveInputLease &&
            validSource(requested) && exact(verified))
            state_=State::accumulating;
    }
    Writer(const Writer&)=delete;
    Writer& operator=(const Writer&)=delete;
    [[nodiscard]] State state() const noexcept { return state_; }

    [[nodiscard]] Feed push(const Block& block) noexcept {
        if (state_!=State::accumulating || block.lease!=lease_) return Feed::ignored;
        const auto reject=[&](State why) noexcept { abandon(why); return Feed::rejected; };
        if (block.source!=source_) return reject(State::wrongSource);
        if (!block.sourceClockKnown || block.discontinuity || (haveFrames_ && end_!=block.firstFrame))
            return reject(State::frameGap);
        if (block.channels.size()!=source_.inputChannels) return reject(State::invalidBlock);
        const auto lane=block.channels[source_.selectedChannel];
        const auto n=lane.size();
        if (!n || n>maxBlockFrames) return reject(State::invalidBlock);
        for (const auto channel:block.channels)
            if (channel.size()!=n) return reject(State::invalidBlock);
        if (n>(std::numeric_limits<std::uint64_t>::max)()-block.firstFrame) return reject(State::frameGap);
        const auto old=pcm_.size();
        if (old/3+n>std::uint64_t(source_.sampleRate)*maxSeconds) return reject(State::limit);
        try {
            pcm_.resize(old+n*3);
            auto offset=old;
            for (const auto sample:lane) {
                if (!std::isfinite(sample)) return reject(State::nonFinite);
                if (sample < -1.f || sample > 1.f) ++clipped_;
                const auto code=static_cast<std::uint32_t>(std::clamp(
                    std::lround(std::clamp(sample,-1.f,1.f)*8388608.f),-8388608L,8388607L));
                for (unsigned shift=0;shift<24;shift+=8)
                    pcm_[offset++]=static_cast<char>((code>>shift)&255u);
            }
        } catch (...) { return reject(State::memoryFailure); }
        if (!haveFrames_) first_=block.firstFrame;
        haveFrames_=true;
        end_=block.firstFrame+n;
        return Feed::accepted;
    }

    void revoke(Id lease) noexcept {
        if (lease==lease_ && state_==State::accumulating) abandon(State::revoked);
    }
    void cancel(Id lease) noexcept {
        if (lease==lease_ && state_==State::accumulating) abandon(State::cancelled);
    }

    // Stop alone, a timer, an old lease and an empty meter aren't proof.
    // Any same-lease source/rate/permission fault invalidates the entire take.
    [[nodiscard]] std::optional<ClosedTake> close(const CloseProof& proof) noexcept {
        if (state_!=State::accumulating || proof.lease!=lease_) return {};
        if (!proof.current.existingSystemPermission) { abandon(State::revoked); return {}; }
        if (!exact(proof.current)) { abandon(State::wrongSource); return {}; }
        if (proof.shutdown!=Shutdown::streamAndCallbacksClosedAndEventsDrained) return {};
        if (!proof.explicitlyStopped) { abandon(State::cancelled); return {}; }
        if (!haveFrames_) { abandon(State::noFrames); return {}; }
        if (proof.exclusiveEnd!=end_) { abandon(State::frameGap); return {}; }
        state_=State::completed;
        return ClosedTake(lease_,destinationRevision_,source_,{source_.sampleRate,1,24,source_.selectedChannel,
                           first_,end_,end_-first_,clipped_},std::move(pcm_));
    }

private:
    static bool validSource(const Source& s) noexcept {
        return s.input && s.incarnation && s.catalog && supports(s.sampleRate) &&
               s.inputChannels && s.inputChannels<=32 && s.selectedChannel<s.inputChannels;
    }
    bool exact(const Observation& o) const noexcept {
        return o.source==source_ && o.available && o.existingSystemPermission && o.nativePlanarFloat32;
    }
    void abandon(State terminal) noexcept {
        state_=terminal;
        std::vector<char>{}.swap(pcm_);
    }
    static_assert(std::uint64_t(maxSeconds)*32000*3+37 <= (std::numeric_limits<std::uint32_t>::max)());
    const Id lease_,destinationRevision_;
    const Source source_;
    State state_{State::unarmed};
    std::vector<char> pcm_;
    bool haveFrames_{};
    std::uint64_t first_{},end_{},clipped_{};
};
} // namespace voxgleam::recording::native_rate_capture
