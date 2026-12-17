#pragma once
#include "core/rack/wasapi_catalog.hpp"
#include "core/recording/raw_input_take.hpp"
#include <bit>
#include <cstring>

namespace voxgleam::recording::wasapi_raw {
namespace wa=voxgleam::rack::wasapi;
namespace raw=voxgleam::recording::raw_input;

enum class Access { unknown, denied, promptedOrRequired, allowed };
enum class Admission { readyForExplicitOpen, missingConsent, permissionUnknown, permissionDenied, staleInput, formatRejected };

// The token comes from the exact same stopped picker snapshot. Generation
// and incarnation belong to the adapter; do not project a name, endpoint
// index, or hash into a cross-session logical ID.
struct Request {
    const wa::CaptureChoice& exactInput;
    raw::Choice expected;
    bool approvedNow{};  // explicit, current Start user action only
};
struct NativeFormat {
    unsigned rate{},channels{},bytesPerFrame{};
    bool sharedFloat32{};
};
struct CheckedInput {
    std::wstring_view exactId; // borrowed from the verified worker-owned endpoint, never a display name
    raw::Id incarnation{},catalog{};
    bool captureFlow{},active{};
    NativeFormat format;
};
[[nodiscard]] inline Admission authorize(const Request& request,Access access,bool refreshedExact) noexcept {
    if (!request.approvedNow) return Admission::missingConsent;
    if (access==Access::denied) return Admission::permissionDenied;
    if (access!=Access::allowed) return Admission::permissionUnknown;
    if (request.exactInput.captureIdForNativeCheck().empty() || !refreshedExact ||
        !request.expected.input || !request.expected.incarnation || !request.expected.catalog)
        return Admission::staleInput;
    const auto& c=request.expected;
    if ((c.rate!=44100 && c.rate!=48000) || !c.channels || c.channels>32 || c.monoChannel>=c.channels)
        return Admission::formatRejected;
    return Admission::readyForExplicitOpen; // NOT open, not yet an Observation
}
[[nodiscard]] inline raw::Observation observe(const Request& request,const CheckedInput& checked,Access access) noexcept {
    const auto& in=request.expected;
    const auto id=request.exactInput.captureIdForNativeCheck();
    const auto truth=!id.empty() && id==checked.exactId &&
        checked.captureFlow && checked.active && checked.incarnation==in.incarnation && checked.catalog==in.catalog;
    const auto format=checked.format.sharedFloat32 && checked.format.rate==in.rate &&
        checked.format.channels==in.channels && checked.format.bytesPerFrame==sizeof(float)*in.channels;
    return {in,truth,access==Access::allowed,format};
}

// An independent input-only capture worker can call this while borrowing a
// GetBuffer packet; the call copies into bounded producer-owned scratch.
// ReleaseBuffer must still run on every successful native GetBuffer, and
// only then may the owner stop the device or publish. No allocation or I/O.
struct PacketView {
    std::span<const std::byte> interleaved;
    unsigned frames{};
    std::uint64_t position{};
    bool positionKnown{}, discontinuity{}, silent{};
};
class PlanarPacket final {
public:
    PlanarPacket(wa::CaptureChoice selected,raw::Choice expected,raw::Id lease)
        :exact_(std::move(selected)),expected_(expected),lease_(lease) {}
    PlanarPacket(const PlanarPacket&)=delete;
    PlanarPacket& operator=(const PlanarPacket&)=delete;

    [[nodiscard]] raw::Feed submit(raw::Take& take,const CheckedInput& stream,Access current,
                                   const PacketView& packet) noexcept {
        static_assert(std::endian::native==std::endian::little && std::numeric_limits<float>::is_iec559 && sizeof(float)==4);
        const auto phase=take.phase(lease_);
        if (phase!=raw::Phase::capturing && phase!=raw::Phase::stopping) return raw::Feed::ignored;
        const auto& selected=expected_;
        const auto observed=observe({exact_,selected},stream,current);
        if (!observed.available || !observed.existingSystemPermission || !observed.nativePlanarFloat32 ||
            !selected.channels || selected.channels>channels_.size()) {
            take.revoke(lease_);
            return raw::Feed::rejected;
        }
        const auto n=packet.frames;
        const bool shape=n && n<=StemTake::maxFrames &&
            (packet.silent || packet.interleaved.size()==std::size_t(n)*stream.format.bytesPerFrame);
        std::array<Samples,32> lanes{};
        if (shape && packet.positionKnown && !packet.discontinuity) {
            for (unsigned c=0;c<selected.channels;++c) {
                auto& row=channels_[c];
                if (packet.silent) std::fill_n(row.begin(),n,0.f);
                else for (std::size_t i=0;i<n;++i) {
                    const auto sample=i*selected.channels+c;
                    std::memcpy(&row[i],packet.interleaved.data()+sample*sizeof(float),sizeof(float));
                }
                lanes[c]=Samples(row.data(),n);
            }
        }
        return take.feed(lease_,{selected.input,selected.incarnation,packet.position,
            {lanes.data(),shape?selected.channels:0},packet.positionKnown,packet.discontinuity});
    }
private:
    const wa::CaptureChoice exact_;
    const raw::Choice expected_;
    const raw::Id lease_;
    std::array<std::array<float,StemTake::maxFrames>,32> channels_{}; // allocate before Start
};

#ifdef _WIN32
enum class NativeCheck { eligibleMetadataOnly, cancelled, stale, denied, unavailable };
struct Result { NativeCheck status{NativeCheck::stale}; std::uint32_t error{}; };
// No IAudioClient activation. Call on a dedicated owner worker after Start
// was explicitly requested, never to test or manufacture privacy permission.
[[nodiscard]] Result checkCaptureIdentity(const wa::CaptureChoice&,
                                           std::stop_token={}) noexcept;
#endif
}
