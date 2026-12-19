#pragma once
#if defined(VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE) && VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE
#if !defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) || !VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE
#error "Long Wet archive bridge requires the separate printed-capture target"
#endif
#include "core/recording/long_wet_archive.hpp"
#include <mutex>
namespace voxgleam::recording::mac_capture {
namespace pg=native_printed_vocal_destination;
class Bridge;

// Per open, never persisted. A new Recorder may reuse take lease #1.
struct LongWetOpening final {};
using Opening=std::shared_ptr<const LongWetOpening>;

// Kept only by that Recorder, independently of the bounded readback evidence.
class ScopedLongWetArchive final {
public:
    class Bound final {
    public:
        static std::optional<Bound> bind(Opening key,raw_input::Id intent,raw_input::Id lease,
                                         const std::shared_ptr<pg::Writer>& exactWriter) noexcept {
            if(!key || !intent) return {};
            auto pending=pg::LongWetArchive::bind(exactWriter,lease);
            if(!pending) return {};
            return Bound{std::move(key),intent,std::move(*pending)};
        }
        // Called immediately after the registration positively drained, BEFORE
        // writer->takeEvidence() consumes its optional short readback.
        std::shared_ptr<const ScopedLongWetArchive> finish(const raw_input::Finished& take) noexcept try {
            if(!archive_.seal(take)) return {};
            return std::shared_ptr<const ScopedLongWetArchive>(new ScopedLongWetArchive(
                std::move(key_),intent_,take,std::move(archive_)));
        } catch(...) {return {};}
    private:
        Bound(Opening key,raw_input::Id intent,pg::LongWetArchive archive)
          :key_(std::move(key)),intent_(intent),archive_(std::move(archive)) {}
        Opening key_;
        raw_input::Id intent_;
        pg::LongWetArchive archive_;
    };

    [[nodiscard]] unsigned rate() const noexcept {return archive_.rate();}
    [[nodiscard]] std::uint64_t frames() const noexcept {return archive_.frames();}
    template<class Current,class Publish>
    [[nodiscard]] pg::LongWetStatus saveGuarded(const pg::LongWetDestination& dest,Current&& current,
                      Publish&& publish,std::stop_token stop={}) const noexcept {
        using S=pg::LongWetStatus;
        const auto valid=[&]{return live_.load(std::memory_order_acquire) && current();};
        // Host's chooser and transport revocation are a separate ordering
        // domain. Acquire ours only inside the final host closure; no file
        // hashing or sample copies under either lock. An unclaimed receipt
        // has never become live; retirement of copied handles is terminal.
        return archive_.saveGuarded(dest,valid,[&](auto&& commit)->S {
            return publish([&]()->S {
                std::lock_guard lock(publication_);
                return live_.load(std::memory_order_acquire)?commit():S::stale;
            });
        },stop);
    }
private:
    friend class Bridge;
    ScopedLongWetArchive(Opening key,raw_input::Id intent,const raw_input::Finished& take,pg::LongWetArchive archive)
        :key_(std::move(key)),intent_(intent),take_(take),archive_(std::move(archive)) {}
    bool admit(const Opening& key,raw_input::Id intent,const raw_input::Finished& take,unsigned rate) const noexcept {
        if(!key || key_!=key || intent!=intent_ || take.lease!=take_.lease || take.kind!=take_.kind ||
           take.firstFrame!=take_.firstFrame || take.endFrame!=take_.endFrame ||
           take.completion!=take_.completion || take.writer.status!=take_.writer.status ||
           take.writer.clippedSamples!=take_.writer.clippedSamples || take.writer.frames!=take_.writer.frames ||
           take.writer.frames!=archive_.frames() || rate!=archive_.rate()) return false;
        return true;
    }
    void activate() const noexcept {
        std::lock_guard lock(publication_);
        if(!retired_) live_.store(true,std::memory_order_release);
    }
    void retire() const noexcept {
        std::lock_guard lock(publication_);
        retired_=true;live_.store(false,std::memory_order_release);
    }
    Opening key_;
    raw_input::Id intent_;
    raw_input::Finished take_;
    pg::LongWetArchive archive_;
    mutable std::mutex publication_;
    mutable std::atomic<bool> live_{false};
    mutable bool retired_{};
};
} // namespace voxgleam::recording::mac_capture
#endif
