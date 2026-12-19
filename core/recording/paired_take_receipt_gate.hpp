// SPDX-License-Identifier: MIT
#pragma once
#include "core/recording/paired_take_receipt.hpp"
#include <functional>
#include <stop_token>
#include <utility>

namespace voxgleam::recording::paired_take_receipt_gate {
namespace receipt=paired_take_receipt;
using Id=std::uint64_t;

struct Scope {
    receipt::Key project{};
    Id owner{},chooser{},catalog{}; // non-reused control generations
    friend bool operator==(const Scope&,const Scope&)=default;
};

// Trusted native registration and exact current selection must independently
// obtain the volume/object identity and a stable birth/incarnation witness
// that detects object identifier reuse. A pathname, inode alone, receipt,
// runtime counter or content hash is not this witness. If unavailable, stop.
struct Object {
    receipt::Key volume{},id{},incarnation{};
    friend bool operator==(const Object&,const Object&)=default;
};
struct Objects {
    Object group{},raw{},wet{};
    friend bool operator==(const Objects&,const Objects&)=default;
};
struct Registration {
    receipt::Fields sealed; // authoritative at immutable pair publication
    Objects objects;
    Id observation{}; // current catalog row generation, not persisted
    friend bool operator==(const Registration&,const Registration&)=default;
};
struct Selection {
    Scope scope;
    Objects objects;
    Id handoff{}; // one exact native selection in this chooser
    bool explicitComplete{},rawReadOnly{},wetReadOnly{};
    friend bool operator==(const Selection&,const Selection&)=default;
};
struct Observed {
    Scope scope;
    std::optional<Registration> registration;
    std::optional<Selection> selection;
    friend bool operator==(const Observed&,const Observed&)=default;
};
struct ReadScope {
    Scope scope;
    Id handoff{};
    Objects objects;
    friend bool operator==(const ReadScope&,const ReadScope&)=default;
};
struct Lane {
    std::uint32_t rate{};
    std::uint64_t frames{};
    receipt::Digest pcm{};
    unsigned channels{};
};
struct Verified {
    // Trusted native worker only, never populated from file metadata. The
    // worker must validate PCM24 format and roles, hash both complete payloads,
    // and confirm exact held descriptors/names before and after reads. It must
    // reject revoked authorization before/during reading. firstFrame is from
    // the independent registration, not inferred from WAV.
    ReadScope selection;
    Lane raw,wet;
};
enum class Status { approved, stale, cancelled, sourceMismatch, interrupted };

// Pure metadata gate. No open/read, paths, key allocation or Binding
// construction. The owner keeps one ticket per chooser, and supplies only
// its independent registration, authorized native selection and observations.
class Gate final {
public:
    Gate(const Gate&)=delete;
    Gate& operator=(const Gate&)=delete;
    Gate(Gate&& x) noexcept : state_(x.state_),unused_(std::exchange(x.unused_,false)) {}
    Gate& operator=(Gate&&)=delete;

    [[nodiscard]] static std::optional<Gate> begin(
            const receipt::UntrustedClaim& claim,const Scope& expected,Observed actual) noexcept {
        if(expected!=actual.scope || !expected.owner || !expected.chooser ||
           !expected.catalog || !actual.registration || !actual.selection) return {};
        const auto& reg=*actual.registration;
        const auto& choice=*actual.selection;
        if(!reg.observation || !choice.handoff || !choice.explicitComplete ||
           !choice.rawReadOnly || !choice.wetReadOnly || choice.scope!=expected ||
           !receipt::detail::valid(reg.sealed) || expected.project!=reg.sealed.project ||
           claim.fields!=reg.sealed || !eligible(reg.objects) || choice.objects!=reg.objects)
            return {};
        return Gate(std::move(actual));
    }

    // Correlation only; never a permission to open or transfer a descriptor.
    [[nodiscard]] std::optional<ReadScope> selected() const noexcept {
        if(!unused_) return {};
        return readScope();
    }

    // Serialized control-owner call after the worker returns. observe must
    // freshly verify the independent row, chooser and exact held objects.
    // install publishes only verified metadata in the same turn; do not
    // yield or reenter owner mutation. This callback supplies no media grant.
    // Any attempt burns the gate. An exceptional callback is not approval.
    template<class Observe,class Install>
    [[nodiscard]] Status finish(Verified worker,Observe&& observe,Install&& install,
                                std::stop_token stop={}) && noexcept try {
        if(!std::exchange(unused_,false)) return Status::stale;
        if(stop.stop_requested()) return Status::cancelled;
        const auto expectedMedia=readScope();
        const auto initial=state_; // observer may retire the original owner
        const auto sealed=initial.registration->sealed;
        if(worker.selection!=expectedMedia ||
           !match(worker.raw,1,sealed,sealed.rawPcm) ||
           !match(worker.wet,2,sealed,sealed.wetPcm)) return Status::sourceMismatch;
        if(std::invoke(observe)!=initial) return Status::stale;
        if(stop.stop_requested()) return Status::cancelled;
        std::invoke(install,sealed);
        return Status::approved;
    } catch(...) {return Status::interrupted;}

private:
    explicit Gate(Observed state) noexcept : state_(std::move(state)) {}
    [[nodiscard]] ReadScope readScope() const noexcept {
        return {state_.scope,state_.selection->handoff,state_.selection->objects};
    }
    [[nodiscard]] static bool wellFormed(const Object& o) noexcept {
        return receipt::detail::nonzero(o.volume) && receipt::detail::nonzero(o.id) &&
               receipt::detail::nonzero(o.incarnation);
    }
    [[nodiscard]] static bool eligible(const Objects& p) noexcept {
        return wellFormed(p.group) && wellFormed(p.raw) && wellFormed(p.wet) &&
               p.group.volume==p.raw.volume && p.group.volume==p.wet.volume &&
               p.raw.id!=p.wet.id && p.raw.id!=p.group.id && p.wet.id!=p.group.id;
    }
    [[nodiscard]] static bool match(const Lane& lane,unsigned channels,
                                   const receipt::Fields& sealed,const receipt::Digest& digest) noexcept {
        return lane.channels==channels && lane.rate==sealed.rate &&
               lane.frames==sealed.frames && lane.pcm==digest;
    }

    Observed state_;
    bool unused_=true;
};
} // namespace voxgleam::recording::paired_take_receipt_gate
