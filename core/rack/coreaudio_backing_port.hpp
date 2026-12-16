#pragma once
#include "core/rack/backing_playback.hpp"

namespace voxgleam::rack::core_audio {

// Owner-thread operation only. The returned generation is for the exact
// already-approved output lease, not a seat number, name or default device.
struct BackingKey {
    Id generation{};
    unsigned rate{};
    friend bool operator==(const BackingKey&,const BackingKey&)=default;
    [[nodiscard]] explicit operator bool() const noexcept { return generation!=0; }
};
enum class BackingAction { play, stop, seek, loop, remove };
struct BackingCommand { BackingAction action{}; std::size_t frame{}; bool enabled{}; };
struct BackingState {
    BackingKey key;
    BackingPosition transport;
    std::size_t totalFrames{};
};
class CoreAudioBackingPort {
public:
    virtual ~CoreAudioBackingPort()=default;
    [[nodiscard]] virtual BackingState backingState() noexcept=0;
    [[nodiscard]] virtual bool mountBacking(BackingKey,PreparedRackBacking&)=0;
    [[nodiscard]] virtual bool controlBacking(BackingKey,BackingCommand) noexcept=0;
};
}
