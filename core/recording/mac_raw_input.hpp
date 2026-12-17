#pragma once
#include "core/recording/raw_input_take.hpp"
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
    Recorder();
    ~Recorder();
    Recorder(const Recorder&)=delete;
    Recorder& operator=(const Recorder&)=delete;

    [[nodiscard]] Start start(const Selected&,const std::filesystem::path& explicitNewDirectory,
                              bool userPressedRecord,bool ownsExclusiveInputTransport) noexcept;
    [[nodiscard]] bool stop() noexcept; // momentary intent; keep polling until terminal
    void cancel() noexcept;
    void service() noexcept; // owner poll, <=100 ms apart while recording
    [[nodiscard]] raw::Phase phase() const noexcept;
    [[nodiscard]] std::optional<raw::Finished> takeFinished() noexcept;
private:
    struct Native;
    std::unique_ptr<Native> native_;
};
#endif
} // namespace voxgleam::recording::mac_raw
