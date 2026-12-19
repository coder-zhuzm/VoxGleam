// SPDX-License-Identifier: MIT
// Device-free, allocation-free stereo callback data path for an explicit
// rendered Wet selection. This file does not construct or authorize a route.
#pragma once
#include "core/playback/sealed_pair_render.hpp"
#include "core/recording/stem_take.hpp"

namespace voxgleam::playback::timeline_stereo_packet {
using Frame=std::uint64_t;
struct Range {
    Frame begin{},end{}; // absolute timeline positions, end exclusive
    friend bool operator==(const Range&,const Range&)=default;
};
struct Cursor {Frame next{};}; // supplied authoritative absolute cursor; one serialized writer

// The owner binds this to the exact one-shot Play, reviewed output and Wet
// authority before handing it to a callback. Release-store zero or a new,
// never-reused value on any cancellation/route/source/window retirement.
// The route retains this atom and the immutable bytes until positive drain.
using Epoch=std::atomic<std::uint64_t>;
static_assert(Epoch::is_always_lock_free,"callback permit requires lock-free generation observations");

enum class Status { rendered, ended, revoked, wrongRate, invalidCursor, invalidOutput };
struct Result {
    Status status;
    std::size_t frames{};
    [[nodiscard]] bool canSubmit() const noexcept {
        return status==Status::rendered || status==Status::ended;
    }
};
class Selection final {
public:
    static constexpr std::size_t maxCallbackFrames=32768; // existing AUHAL and sealed-pair block ceiling

    // Worker/owner only. Bind the canonical immutable stereo PCM24 WAV.
    // Caller owns its storage (no shared ownership operations in the callback);
    // no other mutable aliases may write there. Binding does not begin Play.
    [[nodiscard]] static std::optional<Selection> bind(std::span<const char> canonical,
            Range extent,unsigned rate,const Epoch& live,std::uint64_t exactGeneration) noexcept {
        if((rate!=44100 && rate!=48000) || extent.end<=extent.begin || !exactGeneration ||
           live.load(std::memory_order_acquire)!=exactGeneration)return {};
        const auto count=extent.end-extent.begin;
        if(count>Frame(rate)*app::maxSelectionSeconds)return {};
        const auto bytes=static_cast<std::uint32_t>(count*6u);
        const auto header=recording::pcm24::header(rate,2,bytes);
        if(canonical.size()!=header.size()+bytes ||
           !std::ranges::equal(header,canonical.first(header.size())))return {};
        return Selection(canonical,extent,rate,live,exactGeneration);
    }
    // This remains a cheap native pre-submission gate. When it changes after
    // the filler returned, the native adapter must drop that packet; nothing
    // here promises retraction of frames already submitted to hardware.
    [[nodiscard]] bool permitted() const noexcept {
        return live_->load(std::memory_order_acquire)==generation_;
    }
    [[nodiscard]] Range extent() const noexcept {return extent_;}
    [[nodiscard]] unsigned rate() const noexcept {return rate_;}

    // Existing AUHAL uses two one-channel native-float buffers, not a mono
    // audition lane. Advance only valid committed frames; never seek, loop,
    // rewind, resample, choose a device or infer another timeline cursor.
    // A final packet may carry audio plus a zero-filled tail. At/past an
    // invalid cursor, denied grant or wrong format, never advance the cursor.
    [[nodiscard]] Result fill(std::span<float> left,std::span<float> right,
                              unsigned outputRate,Cursor& cursor) const noexcept {
        const auto overlaps=[&](std::span<float> lane) noexcept {
            if(lane.empty() || lane.size()>maxCallbackFrames)return false;
            const std::less<const void*> before;
            return before(lane.data(),wave_.data()+wave_.size()) &&
                   before(wave_.data(),lane.data()+lane.size());
        };
        const auto leftAliases=overlaps(left),rightAliases=overlaps(right);
        const auto clear=[&]() noexcept {
            // Invalid spans are dropped; never clear through source aliases
            // or write an unbounded/malformed buffer even when revoked.
            if(!leftAliases && left.size()<=maxCallbackFrames)std::ranges::fill(left,0.f);
            if(!rightAliases && right.size()<=maxCallbackFrames)std::ranges::fill(right,0.f);
        };
        if(leftAliases || rightAliases){clear();return {Status::invalidOutput};}
        if(left.empty() || left.size()!=right.size() || left.size()>maxCallbackFrames) {
            clear();return {Status::invalidOutput};
        }
        if(!permitted()){clear();return {Status::revoked};}
        if(cursor.next<extent_.begin || cursor.next>extent_.end){clear();return {Status::invalidCursor};}

        // Reuse the exact existing float packet filler (validation, planar
        // writes, bounded zero-fill and relative range arithmetic). Its
        // cursor is a local translation, never a second transport clock.
        PairCursor relative{cursor.next-extent_.begin};
        const auto result=renderSealedPair(Samples{*this},0,0,{true,{}},outputRate,relative,left,right);
        if(result.status==PairBlockStatus::invalidOutput)return {Status::invalidOutput};
        if(!permitted() || result.status==PairBlockStatus::unavailable) {
            clear();return {Status::revoked};
        }
        if(result.status==PairBlockStatus::rateMismatch)return {Status::wrongRate};
        if(result.status!=PairBlockStatus::rendered && result.status!=PairBlockStatus::endOfTake)
            return {Status::invalidCursor};
        cursor.next=extent_.begin+relative.nextFrame;
        return {result.status==PairBlockStatus::endOfTake?Status::ended:Status::rendered,result.renderedFrames};
    }

private:
    struct Samples {
        const Selection& source;
        struct Timeline {Frame frames;unsigned rate;};
        struct Stereo {float left,right;};
        [[nodiscard]] std::optional<Timeline> timeline(int) const noexcept {
            if(!source.permitted())return {};
            return Timeline{source.extent_.end-source.extent_.begin,source.rate_};
        }
        [[nodiscard]] std::optional<Stereo> at(int,int,Frame frame) const noexcept {
            if(frame>=source.extent_.end-source.extent_.begin ||
               (!(frame%128) && !source.permitted()))return {};
            const auto* p=reinterpret_cast<const unsigned char*>(source.wave_.data())+44+6*frame;
            return Stereo{sample(p),sample(p+3)};
        }
        [[nodiscard]] static float sample(const unsigned char* p) noexcept {
            const auto raw=std::uint32_t(app::detail::u16(p))|(std::uint32_t(p[2])<<16);
            const auto code=static_cast<std::int32_t>(raw)-(raw&0x800000u?0x1000000:0);
            return static_cast<float>(code)/8388608.0f; // lossless for signed PCM24
        }
    };
    Selection(std::span<const char> wave,Range extent,unsigned rate,const Epoch& live,
              std::uint64_t generation) noexcept
        :wave_(wave),extent_(extent),rate_(rate),live_(&live),generation_(generation){}
    std::span<const char> wave_;
    Range extent_;
    unsigned rate_;
    const Epoch* live_;
    std::uint64_t generation_;
};
} // namespace voxgleam::playback::timeline_stereo_packet
