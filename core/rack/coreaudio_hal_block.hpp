#pragma once
#include "core/rack/coreaudio_duplex.hpp"
#include <cstdint>

namespace voxgleam::rack::core_audio {

// Copies only HAL descriptors, never owns the native audio memory.
struct HalBuffer { void* data; std::uint32_t bytes,channels; };
struct HalTimes { double input{},output{}; bool valid{}; };

inline bool checkedHalBuffer(const HalBuffer& b,unsigned frames,unsigned channels) noexcept {
    return b.data && b.channels==channels && frames<=256 && channels<=32 &&
        b.bytes==frames*channels*sizeof(float) &&
        reinterpret_cast<std::uintptr_t>(b.data)%alignof(float)==0;
}
inline unsigned lanes(const IoFormat& f) noexcept {
    return f.layout==Layout::planarFloat32?f.channels:
           f.layout==Layout::interleavedFloat32?1U:0U;
}
inline bool checkedHalShape(std::span<const HalBuffer> buffers,const IoFormat& f) noexcept {
    if (!lanes(f) || !f.exactNativeFloat32 || !f.frames || !f.channels || f.channels>32 ||
        buffers.size()!=lanes(f)) return false;
    const auto perBuffer=f.layout==Layout::planarFloat32?1U:f.channels;
    return std::all_of(buffers.begin(),buffers.end(),[&](auto& b){return checkedHalBuffer(b,f.frames,perBuffer);});
}

[[nodiscard]] inline Disposition deliverHalBlock(CycleReceiver& receiver,std::uint32_t device,
        const IoFormat& capture,const IoFormat& playback,std::span<const HalBuffer> in,
        std::span<const HalBuffer> out,HalTimes times) noexcept {
    if (!checkedHalShape(in,capture) || !checkedHalShape(out,playback) || playback.channels!=2) {
        receiver.fault(RouteFault::changed);
        // The true HAL enters with zeroed output. Leave malformed buffers
        // alone; do not clear an unknown pointer or replay a previous block.
        return Disposition::discard;
    }
    std::array<InputBuffer,32> input{};
    std::array<OutputBuffer,2> output{};
    for (std::size_t i=0;i<in.size();++i)
        input[i].samples={static_cast<const float*>(in[i].data),in[i].bytes/sizeof(float)};
    for (std::size_t i=0;i<out.size();++i)
        output[i].samples={static_cast<float*>(out[i].data),out[i].bytes/sizeof(float)};
    return receiver.cycle({device,std::span(input).first(in.size()),std::span(output).first(out.size()),
                           times.input,times.output,times.valid});
}

// Atomic media gate for a process-local registration. The native block owns
// its callback context even when delivery has stopped.
class HalCallbackGate final {
public:
    [[nodiscard]] bool enter() noexcept {
        const auto before=word_.fetch_add(1,std::memory_order_acq_rel);
        if (!(before&closed)) return true;
        leave();
        return false;
    }
    void leave() noexcept { word_.fetch_sub(1,std::memory_order_release); }
    void shut() noexcept { word_.fetch_or(closed,std::memory_order_acq_rel); }
    [[nodiscard]] bool isShut() const noexcept { return word_.load(std::memory_order_acquire)&closed; }
    [[nodiscard]] bool drained() const noexcept { return word_.load(std::memory_order_acquire)==closed; }
private:
    using Word=std::uint32_t;
    static_assert(std::atomic<Word>::is_always_lock_free);
    static constexpr Word closed=Word{1}<<31;
    std::atomic<Word> word_{};
};
}
