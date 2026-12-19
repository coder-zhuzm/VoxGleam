#pragma once
#include "core/recording/raw_input_take.hpp"
#include "core/recording/mac_long_archive_handoff.hpp"
#include "core/recording/mac_linked_catalog_handoff.hpp"
#if defined(__APPLE__) && defined(VOXGLEAM_BUILD_MAC_RAW_INPUT) && VOXGLEAM_BUILD_MAC_RAW_INPUT
#include "core/recording/native_raw_identity.hpp"
#if defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE
#include "core/recording/mac_printed_vocal.hpp"
#include "core/recording/native_vocal_pair_evidence.hpp"
#endif
#endif
#include <cmath>
#include <string>

namespace voxgleam::recording::mac_raw {
namespace raw=raw_input;

// Selected by the presenter, never from a default, ordinal or friendly name.
// The logical input id for this adapter is the Core Audio AudioDeviceID.
struct Selected {
    raw::Choice input;
    std::string uid; // opaque exact string from the corresponding catalog object
};
// HAL may not expose a device-wide input data-source control (e.g. a
// single USB interface). A known source with ID zero is not absence.
struct InputDataSource {
    bool known{};
    std::uint32_t code{};
    friend bool operator==(const InputDataSource&,const InputDataSource&)=default;
};

// One per native registration. A delivered source-change notification is
// sticky even if a later HAL snapshot reports the original source again.
// No owner thread, AU, allocation, lock or property read in the listener.
class InputSourceWatch final {
public:
    void changed(raw::Take& take,raw::Id epoch) noexcept {
        const auto prior=events_.fetch_add(1,std::memory_order_acq_rel);
        if (!(prior&closed)) take.revoke(epoch);
        events_.fetch_sub(1,std::memory_order_release);
    }
    void recheck(raw::Take& take,raw::Id epoch,InputDataSource expected,
                 std::optional<InputDataSource> read) noexcept {
        if (!read || *read!=expected) take.revoke(epoch);
    }
    // Only after HAL removal succeeds. If a callback is still in flight,
    // no success receipt is possible, and the owner must retry draining.
    [[nodiscard]] bool drain() noexcept {
        events_.fetch_or(closed,std::memory_order_acq_rel);
        return events_.load(std::memory_order_acquire)==closed;
    }
private:
    static_assert(std::atomic<std::uint32_t>::is_always_lock_free);
    static constexpr std::uint32_t closed=std::uint32_t{1}<<31;
    std::atomic<std::uint32_t> events_{}; // high bit closes admission; low bits count live calls

};

// Descriptor-only callback intake; it never creates/opens a Core Audio unit.
struct Lane {
    const void* data{};
    unsigned bytes{}, channels{};
};
[[nodiscard]] inline raw::Feed deliver(raw::Take& take,raw::Id epoch,const raw::Choice& source,
        std::span<const Lane> buffers,unsigned frames,double sampleTime,bool known,
        bool invalidProgress=false) noexcept {
    raw::Packet packet{source.input,source.incarnation,0,{},
                       known && std::isfinite(sampleTime) && sampleTime>=0.0 &&
                       sampleTime<9007199254740992.0 && std::trunc(sampleTime)==sampleTime,
                       invalidProgress};
    if(packet.timeKnown) packet.firstFrame=std::uint64_t(sampleTime);
    std::array<Samples,32> spans{};
    const bool shape=source.channels && source.channels<=spans.size() &&
        buffers.size()==source.channels && frames && frames<=StemTake::maxFrames;
    if(shape) {
        for(std::size_t i=0;i<buffers.size();++i) {
            const auto b=buffers[i];
            if(!b.data || b.channels!=1 || b.bytes!=frames*sizeof(float) ||
               reinterpret_cast<std::uintptr_t>(b.data)%alignof(float))
                return take.feed(epoch,packet); // classified as invalid shape, never read
            spans[i]={static_cast<const float*>(b.data),frames};
        }
        packet.capture=std::span(spans).first(buffers.size());
    }
    return take.feed(epoch,packet);
}

#if defined(__APPLE__) && defined(VOXGLEAM_BUILD_MAC_RAW_INPUT) && VOXGLEAM_BUILD_MAC_RAW_INPUT
// Control owner only; serialized by presenter. No OS permission prompt.
// The presenter supplies positive exclusivity against other VoxGleam
// transports. Don't create the controller from app startup/preferences.
class Recorder final {
public:
    enum class Start { started, busy, unavailable, badDestination, failedOrQuarantined };
    struct Completed {
        raw::Finished finished;
        std::optional<native_raw_identity::Evidence> identity;
#if defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE
        std::optional<native_printed_vocal_destination::Evidence> vocalPair{};
#if defined(VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE) && VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE
        std::shared_ptr<const mac_capture::ScopedLongWetArchive> wetArchive{};
#endif
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
        std::optional<mac_linked_catalog::Closed> linkedCatalog{};
#endif
#endif
    };
    Recorder();
    ~Recorder();
    Recorder(const Recorder&)=delete;
    Recorder& operator=(const Recorder&)=delete;

    [[nodiscard]] Start start(const Selected&,const std::filesystem::path& explicitNewDirectory,
                              bool userPressedRecord,bool ownsExclusiveInputTransport,
                              std::optional<native_raw_identity::FolderGrant> reviewedPrivateFolder={}
#if defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) && VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE
                              ,std::optional<mac_printed_vocal::Settings> printed={}
#endif
#if defined(VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE) && VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE
                              ,mac_capture::Opening archiveKey={},raw::Id archiveIntent=0
#endif
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
                              ,std::optional<mac_linked_catalog::Context> linkedCatalog={}
#endif
                              ) noexcept;
    [[nodiscard]] bool stop() noexcept; // momentary intent; keep polling until terminal
    void cancel() noexcept;
    void service() noexcept; // owner poll, <=100 ms apart while recording
    [[nodiscard]] raw::Phase phase() const noexcept;
    [[nodiscard]] std::optional<raw::Finished> takeFinished() noexcept;
    [[nodiscard]] std::optional<Completed> takeFinishedWithIdentity() noexcept;
private:
    struct Native;
    std::unique_ptr<Native> native_;
};
#endif
} // namespace voxgleam::recording::mac_raw
