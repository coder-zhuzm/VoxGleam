#pragma once
#include "core/use_case/publish.hpp"
#include "core/use_case/wav.hpp"
#include "take_checkpoint.hpp"
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <utility>

namespace voxgleam::recording {

// Explicit opt-in only. Raw is the unshifted mono input before processing;
// dry is a separate caller-supplied, latency-aligned mono stem, never a
// substitute for raw. Wet and mix must be on the same compensated timeline.
struct Tracks { bool raw{}, dry{}, wet{}, mix{}; };
struct TakeConfig {
    unsigned sampleRate{};
    // Known producers can pin their first frame. A device graph stamps it
    // with the first accepted callback instead of predicting from the UI.
    std::optional<std::uint64_t> firstFrame{std::uint64_t{0}};
    Tracks tracks;
    bool interruptedRecovery{}; // Opt-in disk checkpoints; never used by the audio producer.
};
// Byte-only PCM24 header, shared with the isolated Windows file sink.
// Callers still validate rate, channel count and RIFF limits.
namespace pcm24 {
[[nodiscard]] inline std::array<char,44> header(unsigned rate,unsigned channels,
                                                std::uint32_t bytes) noexcept {
    std::array<char,44> out{};
    const auto text=[&](unsigned at,const char* four) {
        for(unsigned i=0;i<4;++i) out[at+i]=four[i];
    };
    const auto le=[&](unsigned at,unsigned size,std::uint32_t value) {
        for(unsigned i=0;i<size;++i) out[at+i]=static_cast<char>((value>>(8*i))&255u);
    };
    const auto stride=channels*3u;
    text(0,"RIFF");le(4,4,36u+bytes+(bytes&1u));
    text(8,"WAVE");text(12,"fmt ");le(16,4,16);
    le(20,2,1);le(22,2,channels);le(24,4,rate);le(28,4,rate*stride);
    le(32,2,stride);le(34,2,24);text(36,"data");le(40,4,bytes);
    return out;
}
}

using Samples = std::span<const float>;
struct Stereo { Samples left, right; };
struct Taps {
    std::uint64_t firstFrame{};
    std::size_t frames{};
    Samples raw, dry;
    Stereo wet, mix;
};

enum class TakeStatus : unsigned {
    capturing, published, cancelled, badConfig, destinationExists, openFailed,
    invalidBlock, frameGap, queueFull, nonFinite, riffLimit, writeFailed,
    noFrames, publishFailed
};

struct TakeReport {
    TakeStatus status{};
    std::uint64_t frames{}; // Only nonzero for a completely published take.
    std::array<std::uint64_t,4> clippedSamples{}; // raw / dry / wet / mix
};

// Optional raw-only publisher. The existing queue, serializer and close
// handshake remain the only source of bytes. Implementations live on the
// serialized non-RT owner and must be single-publication, fail-closed.
class RawTakeSink {
public:
    virtual ~RawTakeSink()=default;
    virtual bool appendPacked(std::span<const char>) noexcept=0;
    virtual TakeStatus publishRaw(std::uint64_t frames) noexcept=0;
    virtual void abandon() noexcept=0;
};

// Optional descriptor-pinned publisher for an explicit RAW+printed-vocal
// pair. Receives the same packed data as the file writer, only on its
// serialized non-RT owner. wet=false means mono physical RAW; wet=true
// means stereo printed vocal. A publisher may report success only if
// both WAVs were finalized and published together, with no replacement.
class PrintedTakeSink {
public:
    virtual ~PrintedTakeSink()=default;
    virtual bool appendPackedPairTrack(bool wet,std::span<const char>) noexcept=0;
    virtual TakeStatus publishPair(std::uint64_t frames) noexcept=0;
    // A linked writer may need the actual first accepted timestamp for its
    // staged receipt. Existing pair sinks keep their exact original call.
    virtual TakeStatus publishPairAt(std::uint64_t firstFrame,std::uint64_t frames) noexcept {
        (void)firstFrame;return publishPair(frames);
    }
    virtual void abandon() noexcept=0;
};

// Construct on a non-RT control/worker thread before exposing to the producer.
// push(): one audio producer only, no file access, allocation, lock or wait.
// drain(): one background consumer. Poll regularly; the queue is bounded,
// not a promise about disk latency. status() is observable from any thread.
// Stop/detach the producer and establish a happens-before edge before finish()
// or cancel() on the consumer. Destroy only after both have quiesced.
// All failures latch. One bad block invalidates the whole take, never just
// one file. Destruction without finish() abandons the pending directory.
class StemTake final {
public:
    static constexpr std::size_t maxFrames = 2048;
    static constexpr unsigned queueBlocks = 32;

    StemTake(const std::filesystem::path& destination, TakeConfig config,
             std::shared_ptr<RawTakeSink> rawOnlySink={},
             std::shared_ptr<PrintedTakeSink> printedSink={})
        : config_(config), first_(config.firstFrame), next_(first_.value_or(0)),
          rawSink_(std::move(rawOnlySink)), printedSink_(std::move(printedSink)) {
        const auto t = config.tracks;
        enabled_ = {t.raw, t.dry, t.wet, t.mix};
        if ((config.sampleRate != 44100 && config.sampleRate != 48000) ||
            !(t.raw || t.dry || t.wet || t.mix) ||
            (rawSink_ && (!t.raw || t.dry || t.wet || t.mix || config.interruptedRecovery)) ||
            (printedSink_ && (rawSink_ || !t.raw || t.dry || !t.wet || t.mix || config.interruptedRecovery)) ||
            destination.empty() || destination.filename().empty() ||
            destination.filename() == "." || destination.filename() == "..") {
            fail(TakeStatus::badConfig);
            return;
        }
        try {
            slots_ = std::make_unique<Slot[]>(queueBlocks);
            if (rawSink_ || printedSink_) return;
            // Freeze relative paths now, not at the time of publication.
            batch_.emplace(std::filesystem::absolute(destination), false);
            if (config_.interruptedRecovery) recovery::reserveTakeIdentity(*batch_);
            for (unsigned i = 0; i < streams_.size(); ++i) {
                if (!enabled_[i]) continue;
                auto& f = streams_[i];
                f.exceptions(std::ios::badbit | std::ios::failbit);
                f.open(batch_->create(names_[i]), std::ios::binary);
                header(f, i, 0);
            }
        } catch (const app::detail::Invalid&) {
            fail(TakeStatus::destinationExists);
        } catch (...) {
            fail(TakeStatus::openFailed);
        }
    }

    ~StemTake() {
        if(status()!=TakeStatus::published) abandonSink();
    }

    [[nodiscard]] TakeStatus status() const noexcept {
        return state_.load(std::memory_order_acquire);
    }

    [[nodiscard]] bool push(const Taps& b) noexcept {
        if (status() != TakeStatus::capturing) return false;
        if ((first_ && b.firstFrame != next_) ||
            b.frames > std::numeric_limits<std::uint64_t>::max() - b.firstFrame)
            return fail(TakeStatus::frameGap);
        if (!b.frames || b.frames > maxFrames) return fail(TakeStatus::invalidBlock);
        const auto first = first_.value_or(b.firstFrame);
        const auto count = b.firstFrame - first + b.frames;
        const auto stride = (enabled_[2] || enabled_[3]) ? 6u : 3u;
        // RIFF size excludes the first eight bytes, includes odd padding.
        if (count > (std::numeric_limits<std::uint32_t>::max() - 37u) / stride)
            return fail(TakeStatus::riffLimit);
        const auto head = head_.load(std::memory_order_relaxed);
        if (head - tail_.load(std::memory_order_acquire) == queueBlocks)
            return fail(TakeStatus::queueFull);
        auto& slot = slots_[head % queueBlocks];
        const std::array<Samples,6> channels{
            b.raw, b.dry, b.wet.left, b.wet.right, b.mix.left, b.mix.right
        };
        for (unsigned i = 0; i < enabled_.size(); ++i) {
            if (!enabled_[i]) continue;
            for (unsigned c = 0; c < width(i); ++c) {
                const auto ch = offset_[i] + c;
                if (channels[ch].size() != b.frames) return fail(TakeStatus::invalidBlock);
                std::copy_n(channels[ch].data(), b.frames, slot.audio[ch].data());
            }
        }
        slot.frames = b.frames;
        slot.firstFrame = b.firstFrame;
        first_ = first;
        next_ = b.firstFrame + b.frames;
        head_.store(head + 1, std::memory_order_release);
        return true; // Enqueued, not yet committed. Always inspect finish().
    }

    // Write the snapshot of pending slots. Later arrivals wait for the next poll.
    TakeStatus drain() noexcept {
        const auto stop = head_.load(std::memory_order_acquire);
        auto tail = tail_.load(std::memory_order_relaxed);
        try {
            while (tail != stop && status() == TakeStatus::capturing) {
                const auto& b = slots_[tail % queueBlocks];
                for (unsigned i = 0; i < enabled_.size(); ++i) {
                    if (!enabled_[i]) continue;
                    if (!writeSamples(i, b)) return status();
                }
                if (!written_) writtenFirst_ = b.firstFrame;
                written_ += b.frames;
                tail_.store(++tail, std::memory_order_release);
            }
            if (config_.interruptedRecovery && status()==TakeStatus::capturing
                && written_-checkpointed_>=config_.sampleRate) checkpoint();
        } catch (...) {
            fail(TakeStatus::writeFailed);
        }
        return status();
    }

    // Caller supplies the actual end of the source interval (exclusive), so
    // a dropped final callback cannot quietly turn into a shorter recording.
    [[nodiscard]] TakeReport finish(std::uint64_t endFrame) noexcept {
        if (status() == TakeStatus::capturing) {
            if (!first_) fail(TakeStatus::noFrames);
            else if (endFrame != next_) fail(TakeStatus::frameGap);
            else if (endFrame == *first_) fail(TakeStatus::noFrames);
            else if (drain() == TakeStatus::capturing) publish();
        }
        if (status() != TakeStatus::published) discard();
        return report();
    }

    [[nodiscard]] TakeReport cancel() noexcept {
        if (status() != TakeStatus::published) {
            fail(TakeStatus::cancelled);
            discard();
        }
        return report();
    }

private:
    static_assert(std::atomic<TakeStatus>::is_always_lock_free);
    static_assert(std::atomic<unsigned>::is_always_lock_free);
    struct Slot {
        std::size_t frames{};
        std::uint64_t firstFrame{};
        std::array<std::array<float,maxFrames>,6> audio{};
    };
    static constexpr std::array<unsigned,4> offset_{0,1,2,4};
    static constexpr std::array<const char*,4> names_{"raw.wav","dry.wav","wet.wav","mix.wav"};
    static constexpr unsigned width(unsigned i) noexcept { return i < 2 ? 1u : 2u; }

    bool fail(TakeStatus reason) noexcept {
        auto expected = TakeStatus::capturing;
        state_.compare_exchange_strong(expected, reason, std::memory_order_relaxed);
        return false;
    }
    TakeReport report() const noexcept {
        const auto s = status();
        return {s, s == TakeStatus::published ? written_ : 0, clipped_};
    }
    void discard() noexcept {
        // Close before removing pending files, including on Windows.
        for (auto& f : streams_) {
            if (!f.is_open()) continue;
            try { f.close(); } catch (...) { /* original error is latched */ }
        }
        batch_.reset();
        abandonSink();
    }
    void abandonSink() noexcept {
        if(rawSink_) rawSink_->abandon();
        // The pair publisher owns both handles; abandon it only once.
        if(printedSink_) { printedSink_->abandon(); printedSink_.reset(); }
    }

    void header(std::ostream& f, unsigned i, std::uint32_t bytes) const {
        const auto packed=pcm24::header(config_.sampleRate,width(i),bytes);
        f.write(packed.data(),static_cast<std::streamsize>(packed.size()));
    }

    bool writeSamples(unsigned i, const Slot& b) {
        std::array<char,maxFrames * 6> packed;
        std::size_t n = 0;
        for (std::size_t f = 0; f < b.frames; ++f) {
            for (unsigned c = 0; c < width(i); ++c) {
                const auto v = b.audio[offset_[i] + c][f];
                if (!std::isfinite(v)) return fail(TakeStatus::nonFinite);
                if (v < -1.f || v > 1.f) ++clipped_[i];
                const auto code = static_cast<std::uint32_t>(std::clamp(
                    std::lround(std::clamp(v,-1.f,1.f) * 8388608.f), -8388608L, 8388607L));
                for (unsigned shift = 0; shift < 24; shift += 8)
                    packed[n++] = static_cast<char>((code >> shift) & 255u);
            }
        }
        if(rawSink_) {
            if(!rawSink_->appendPacked({packed.data(),n})) return fail(TakeStatus::writeFailed);
            return true;
        }
        if(printedSink_) {
            if(!printedSink_->appendPackedPairTrack(i==2,{packed.data(),n}))
                return fail(TakeStatus::writeFailed);
            return true;
        }
        streams_[i].write(packed.data(), static_cast<std::streamsize>(n));
        if (config_.interruptedRecovery) digests_[i].update({packed.data(),n});
        return true;
    }

    void checkpoint() {
        if (written_==checkpointed_) return;
        std::string body="VOXGLEAM_PCM24_CHECKPOINT_1\nid "+batch_->stage.filename().string()
            +"\nrate "+std::to_string(config_.sampleRate)+"\nfirst "+std::to_string(writtenFirst_)
            +"\nframes "+std::to_string(written_)+"\n";
        for (unsigned i=0;i<enabled_.size();++i) {
            if (!enabled_[i]) continue;
            streams_[i].flush();
            recovery::syncFile(batch_->stage/names_[i]);
            body+=std::string("stem ")+names_[i]+" "+std::to_string(width(i))+" "
                +std::to_string(written_*width(i)*3u)+" "+digests_[i].digest()+"\n";
        }
        recovery::persist(batch_->stage,body);
        checkpointed_=written_;
    }

    void publish() noexcept {
        if (!first_ || writtenFirst_ != *first_ || written_ != next_ - *first_) {
            fail(TakeStatus::frameGap);
            return;
        }
        if(rawSink_ || printedSink_) {
            const auto outcome=rawSink_?rawSink_->publishRaw(written_):printedSink_->publishPairAt(*first_,written_);
            if(outcome==TakeStatus::published) state_.store(outcome,std::memory_order_release);
            else fail(outcome==TakeStatus::destinationExists || outcome==TakeStatus::writeFailed?
                      outcome:TakeStatus::publishFailed);
            return;
        }
        try {
            // Anchor the complete final prefix before repairing RIFF sizes.
            if (config_.interruptedRecovery) checkpoint();
            for (unsigned i = 0; i < streams_.size(); ++i) {
                if (!enabled_[i]) continue;
                auto& f = streams_[i];
                const auto bytes = static_cast<std::uint32_t>(written_ * width(i) * 3u);
                if (bytes & 1u) f.put('\0');
                f.seekp(0);
                header(f, i, bytes);
                f.close();
            }
        } catch (...) {
            fail(TakeStatus::writeFailed);
            return;
        }
        try {
            batch_->publish({});
            state_.store(TakeStatus::published, std::memory_order_release);
        } catch (const app::detail::Invalid&) {
            fail(TakeStatus::destinationExists);
        } catch (...) {
            fail(TakeStatus::publishFailed);
        }
    }

    std::array<recovery::Sha256,4> digests_{};
    std::uint64_t checkpointed_{};
    TakeConfig config_;
    std::array<bool,4> enabled_{};
    std::atomic<TakeStatus> state_{TakeStatus::capturing};
    std::unique_ptr<Slot[]> slots_;
    std::atomic<unsigned> head_{}, tail_{};
    std::optional<std::uint64_t> first_; // initialized by producer; finish only after detach/handshake
    std::uint64_t next_{}; // producer
    std::uint64_t writtenFirst_{},written_{}; // consumer, frame stamps are copied through the queue
    std::array<std::uint64_t,4> clipped_{};
    // Streams must be destroyed before Batch, which cleans up an incomplete take.
    std::optional<app::detail::Batch> batch_;
    std::array<std::ofstream,4> streams_;
    std::shared_ptr<RawTakeSink> rawSink_;
    std::shared_ptr<PrintedTakeSink> printedSink_;
};
} // namespace voxgleam::recording
