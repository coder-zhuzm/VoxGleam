// SPDX-License-Identifier: MIT
#pragma once
#include "core/recording/paired_take_receipt_gate.hpp"

namespace voxgleam::recording::paired_take_catalog {
namespace g=paired_take_receipt_gate;
namespace r=paired_take_receipt;

// Rows belong solely to an independently trusted app-private catalog, never
// a selected take folder. A checksum detects corruption, not enrollment.
// One immutable row per (project,take). No replacement, restore or import.
struct Address {
    r::Key project{},take{};
    friend bool operator==(const Address&,const Address&)=default;
};
struct WriterSeal {
    r::Fields sealed;
    g::Objects exact;
};
enum class Write { stored, collision, unsupported, syncUnconfirmed, invalid, failed };
inline constexpr std::size_t bodyBytes=8+4+r::encodedBytes+9*16, rowBytes=bodyBytes+32;
using Encoded=std::array<std::uint8_t,rowBytes>;

namespace detail {
struct Row {r::Fields sealed;g::Objects exact;};
inline constexpr std::array<std::uint8_t,8> magic{'V','G','P','A','I','R','D','B'};
inline constexpr std::uint32_t schema=1;

[[nodiscard]] inline bool eligible(const g::Objects& x) noexcept {
    for(const auto* a:{&x.group,&x.raw,&x.wet})
        if(!r::detail::nonzero(a->id) || !r::detail::nonzero(a->volume) ||
           !r::detail::nonzero(a->incarnation) || a->volume!=x.group.volume) return false;
    return x.raw.id!=x.wet.id && x.group.id!=x.raw.id && x.group.id!=x.wet.id;
}
[[nodiscard]] inline std::optional<Encoded> encode(const Row& row) noexcept try {
    if(!eligible(row.exact)) return {};
    const auto sealed=r::encode(row.sealed);
    if(!sealed) return {};
    Encoded b{};
    auto out=std::copy(magic.begin(),magic.end(),b.begin());
    *out++=static_cast<std::uint8_t>(schema);out+=3; // u32 LE, high octets zero in schema 1
    out=std::copy(sealed->begin(),sealed->end(),out);
    for(const auto* a:{&row.exact.group,&row.exact.raw,&row.exact.wet}) {
        out=std::copy(a->volume.begin(),a->volume.end(),out);
        out=std::copy(a->id.begin(),a->id.end(),out);
        out=std::copy(a->incarnation.begin(),a->incarnation.end(),out);
    }
    if(out!=b.begin()+bodyBytes) return {};
    const auto sum=r::detail::checksum(std::span<const std::uint8_t>(b).first(bodyBytes));
    if(!sum) return {};
    std::copy(sum->begin(),sum->end(),out);
    return b;
} catch(...) {return {};}
[[nodiscard]] inline std::optional<Row> decode(const Encoded& bytes) noexcept try {
    const auto all=std::span<const std::uint8_t>(bytes);
    r::detail::Reader reader{all};
    if(reader.take<8>()!=magic || reader.number(4)!=schema) return {};
    const auto sum=r::detail::checksum(all.first(bodyBytes));
    if(!sum || !std::equal(sum->begin(),sum->end(),bytes.begin()+bodyBytes)) return {};
    auto sealed=r::parse(all.subspan(reader.at,r::encodedBytes));
    if(sealed.error!=r::Error::none || !sealed.claim) return {};
    reader.at+=r::encodedBytes;
    const auto object=[&]{return g::Object{reader.take<16>(),reader.take<16>(),reader.take<16>()};};
    g::Objects objects{object(),object(),object()};
    if(reader.at!=bodyBytes || !eligible(objects)) return {};
    return Row{sealed.claim->fields,objects};
} catch(...) {return {};}
}

// Invoke only on the publisher's private branch after exact close/drain and
// exclusive verified publication. WriterSeal is not an authority token; UI,
// receipt import, restart and path-based recovery cannot produce it. The port
// must pin the trusted store, write durably and not overwrite; a visible row
// of uncertain durability must be reported distinctly (no blind retry).
template<class InsertOnlyStore>
[[nodiscard]] Write registerNew(const WriterSeal& publication,InsertOnlyStore&& insertNew) noexcept try {
    const auto row=detail::encode({publication.sealed,publication.exact});
    if(!row) return Write::invalid;
    return std::invoke(insertNew,Address{publication.sealed.project,publication.sealed.take},*row);
} catch(...) {return Write::failed;}

// Lookup only within an explicit current choice. A key from an untrusted
// receipt may name the exact metadata row, not another location or media file.
// Port returns optional<Encoded> only from the trusted independent store,
// with exact-size/no trailing bytes. Gate still requires a freshly verified
// WAV proof and revocable observation. No media grant or Binding is created.
template<class TrustedLookup>
[[nodiscard]] std::optional<g::Registration> findAfterChoice(const g::Scope& current,
        const r::Key& take,const g::Selection& choice,g::Id currentObservation,
        TrustedLookup&& lookup) noexcept try {
    if(!current.owner || !current.chooser || !current.catalog || !currentObservation ||
       !r::detail::nonzero(current.project) || !r::detail::nonzero(take) ||
       choice.scope!=current || !choice.handoff || !choice.explicitComplete ||
       !choice.rawReadOnly || !choice.wetReadOnly || !detail::eligible(choice.objects)) return {};
    const std::optional<Encoded> bytes=std::invoke(lookup,Address{current.project,take});
    if(!bytes) return {};
    const auto row=detail::decode(*bytes);
    if(!row || row->sealed.project!=current.project || row->sealed.take!=take || row->exact!=choice.objects)
        return {};
    return g::Registration{row->sealed,row->exact,currentObservation};
} catch(...) {return {};}
} // namespace voxgleam::recording::paired_take_catalog
