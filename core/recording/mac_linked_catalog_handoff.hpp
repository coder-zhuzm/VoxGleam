// SPDX-License-Identifier: MIT
#pragma once
#if defined(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION) && VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION
#if !defined(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE) || !VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE
#error "Linked catalog publication requires the separate printed pair recorder"
#endif
#include "core/recording/native_printed_vocal_destination.hpp"
#if defined(__APPLE__)
#include <sys/attr.h>
#endif

namespace voxgleam::recording::mac_linked_catalog {
namespace pg=native_printed_vocal_destination;
namespace raw=raw_input;
namespace r=paired_take_receipt;
namespace c=paired_take_catalog;

// Supplied by the explicit project owner, not by open/restore, a microphone
// permission, saved filename or sidecar. This is a fresh, non-reused intent
// check, kept current by the serialized product owner, with no user callbacks.
struct ProjectAuthority {
    virtual ~ProjectAuthority()=default;
    [[nodiscard]] virtual bool current(raw::Id exactIntent) const noexcept=0;
};
struct Context {
    raw::Id intent{};
    r::Key project{},take{},volume{};
    std::uint64_t incarnation{};
    std::shared_ptr<const native_paired_take_catalog::Store> independent;
    std::shared_ptr<const ProjectAuthority> authority;
    [[nodiscard]] bool current() const noexcept {
        return intent && r::detail::nonzero(project) && r::detail::nonzero(take) &&
               r::detail::nonzero(volume) && incarnation && independent && authority &&
               authority->current(intent);
    }
};

#if defined(__APPLE__)
// ATTR_VOL_UUID from the same already authorized native FD, rather than a
// pathname, temporary device number or anticipated sidecar/catalog entry.
[[nodiscard]] inline bool sameApfsVolume(int exactDirectory,const r::Key& expected) noexcept {
    struct stat before{},after{};
    if(!pg::fd::privateDirectory(exactDirectory,before)) return false;
    struct attrlist query{};
    query.bitmapcount=ATTR_BIT_MAP_COUNT;query.volattr=ATTR_VOL_INFO|ATTR_VOL_UUID;
    struct Result {std::uint32_t bytes{};r::Key uuid{};} result;
    static_assert(sizeof(Result)==20 && offsetof(Result,uuid)==4);
    return ::fgetattrlist(exactDirectory,&query,&result,sizeof(result),0)==0 &&
           result.bytes==sizeof(result) && r::detail::nonzero(result.uuid) && result.uuid==expected &&
           pg::fd::privateDirectory(exactDirectory,after) && pg::fd::same(before,after);
}
#endif

[[nodiscard]] inline bool exactPositive(const raw::Finished& done,raw::Id lease) noexcept {
    return lease && done.lease==lease && done.completion==raw::Phase::sealed &&
           done.kind==raw::RecordingKind::rawAndPrintedVocal && done.writer.status==TakeStatus::published &&
           done.writer.frames && done.endFrame>done.firstFrame && done.endFrame-done.firstFrame==done.writer.frames;
}
[[nodiscard]] inline bool equalReceipt(const raw::Finished& a,const raw::Finished& b) noexcept {
    return a.lease==b.lease && a.completion==b.completion && a.kind==b.kind &&
           a.writer.status==b.writer.status && a.writer.frames==b.writer.frames &&
           a.writer.clippedSamples==b.writer.clippedSamples && a.firstFrame==b.firstFrame && a.endFrame==b.endFrame;
}

class Armed;
// Pure handoff. No device calls and never materializes a writer from an
// external receipt. Keep it only for one backend Result until Bridge decides
// whether the exact accepted user transport and source are still current.
class Closed final {
public:
    Closed(Closed&&)=default;
    Closed(const Closed&)=delete;
    Closed& operator=(const Closed&)=delete;
    Closed& operator=(Closed&&)=default;
    template<class StillOwner>
    [[nodiscard]] c::Write enroll(raw::Id intent,const raw::Finished& accepted,StillOwner&& stillOwner) && noexcept try {
        auto writer=std::move(writer_);
        const auto bound=context_;
        const auto fresh=[&]{return bound.intent==intent && bound.current() && std::invoke(stillOwner);};
        if(!writer || !equalReceipt(accepted,finished_) || !fresh()) return c::Write::invalid;
        return writer->registerLinked(accepted,raw::Drain::closedAndDrained,fresh);
    } catch(...) {return c::Write::failed;}
private:
    friend class Armed;
    Closed(Context ctx,const raw::Finished& done,std::shared_ptr<pg::Writer> writer) noexcept
        :context_(std::move(ctx)),finished_(done),writer_(std::move(writer)){}
    Context context_;
    raw::Finished finished_;
    std::shared_ptr<pg::Writer> writer_;
};

class Armed final {
public:
    Armed(Armed&&)=default;
    Armed(const Armed&)=delete;
    Armed& operator=(const Armed&)=delete;

    [[nodiscard]] static std::optional<Armed> bind(Context ctx,raw::Id lease,
                                                  std::shared_ptr<pg::Writer> exactWriter) noexcept {
        if(!exactWriter || !lease || !ctx.current() ||
           !exactWriter->armLinkedCatalog({ctx.project,ctx.take,ctx.volume,ctx.incarnation,lease,ctx.independent})) return {};
        return Armed(std::move(ctx),lease,std::move(exactWriter));
    }

    [[nodiscard]] std::optional<Closed> seal(const raw::Finished& done,raw::Drain drain) && noexcept {
        auto writer=std::move(writer_);
        if(!writer || drain!=raw::Drain::closedAndDrained || !exactPositive(done,lease_) || !context_.current()) return {};
        return Closed(std::move(context_),done,std::move(writer));
    }
private:
    Armed(Context ctx,raw::Id lease,std::shared_ptr<pg::Writer> writer) noexcept
        :context_(std::move(ctx)),lease_(lease),writer_(std::move(writer)){}
    Context context_;
    raw::Id lease_{};
    std::shared_ptr<pg::Writer> writer_;
};
} // namespace voxgleam::recording::mac_linked_catalog
#endif
