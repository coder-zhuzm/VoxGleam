// MIT. Versioned edit-list component of a VoxGleam project, not a media container.
#pragma once
#include "core/timeline/take_edits.hpp"
#include "core/recording/checkpoint_sha256.hpp"
#include <istream>
#include <ostream>

namespace voxgleam::timeline::document {
using Key = std::array<std::uint8_t,16>;
using Digest = std::array<std::uint8_t,32>;
using Bytes = std::vector<std::uint8_t>;

// Provided solely by the host's fresh, project-scoped, authorized media
// catalog. A saved key/hash, matching pathname, or session token is not
// authority to read anything. current is NEVER deserialized from the file.
struct Binding {
    Key key{};
    std::uint64_t publishedVersion{}; // persistent incarnation, never recycle
    Digest rawPcm{}, wetPcm{};        // original sealed ordered PCM payloads
    SourceStamp current{};
};
enum class Error {
    none, invalidCatalog, invalidProject, wrongProject, staleEdit, missingSource,
    changedSource, badFormat, unsupportedVersion, checksum, invalidLayout, limit
};
struct Saved { Error error{Error::none}; Bytes bytes; };
struct Loaded { Error error{Error::none}; std::optional<Editor> editor; };

namespace wire {
inline constexpr std::array<std::uint8_t,8> magic{'V','G','L','I','N','K','E','D'};
inline constexpr std::uint32_t version=1;
inline constexpr std::size_t header=8+4+16+4+4;
inline constexpr std::size_t row=16+8+32+32+8+8+8+8+8+8;
inline constexpr std::size_t trailer=64; // lower-case SHA256 hex of preceding bytes, not a signature
inline constexpr std::size_t maxBytes=header+maxClips*row+trailer;
template<class Array> inline bool nonzero(const Array& value) noexcept {
    return std::ranges::any_of(value,[](auto b){return b!=0;});
}
template<class Array> inline void put(Bytes& bytes,const Array& a) {
    bytes.insert(bytes.end(),a.begin(),a.end());
}
inline void number(Bytes& b,std::uint64_t v,unsigned width) {
    for(unsigned i=0;i<width;++i) {b.push_back(static_cast<std::uint8_t>(v));v>>=8;}
}
// Internal cursor. load first validates minimum header and then exact, bounded
// row count/length before consuming fixed-width rows; no imported offsets.
struct Cursor {
    std::span<const std::uint8_t> left;
    template<std::size_t N> std::array<std::uint8_t,N> get() {
        std::array<std::uint8_t,N> out{};std::copy_n(left.begin(),N,out.begin());left=left.subspan(N);return out;
    }
    std::uint64_t number(unsigned width) {
        std::uint64_t value{};for(unsigned i=0;i<width;++i) value|=std::uint64_t(left[i])<<(8*i);
        left=left.subspan(width);return value;
    }
};
inline std::string checksum(std::span<const std::uint8_t> b) {
    recording::recovery::Sha256 h;
    h.update({reinterpret_cast<const char*>(b.data()),b.size()}); return h.digest();
}
struct Index {
    std::vector<SourceStamp> stamps;
    std::vector<const Binding*> byKey;
};
inline std::optional<Index> index(std::span<const Binding> live) {
    if(live.size()>maxSources) return {};
    Index idx; idx.stamps.reserve(live.size());idx.byKey.reserve(live.size());
    for(const auto& b:live) {
        if(!nonzero(b.key)||!b.publishedVersion||!nonzero(b.rawPcm)||!nonzero(b.wetPcm)) return {};
        idx.stamps.push_back(b.current);idx.byKey.push_back(&b);
    }
    if(!timeline::detail::validCatalog(idx.stamps)) return {};
    std::ranges::sort(idx.byKey,{},&Binding::key);
    if(std::ranges::adjacent_find(idx.byKey,std::equal_to<>{},&Binding::key)!=idx.byKey.end()) return {};
    return idx;
}
} // namespace wire

// Store only canonical edit metadata. The envelope is LE magic, u32 version,
// 16-byte project, u32 rate/count; then one fixed row per ordered clip:
// 16-byte source key, u64 source version, raw/wet 32-byte digests, u64
// firstFrame/frames, u64 clipId/begin/end/timelineBegin; then checksum text.
// Session IDs, permissions, undo/redo, paths, audio, plug-ins and settings are
// deliberately not serialized. Call host I/O on an explicit saved snapshot.
[[nodiscard]] inline Saved save(const Key& project,const Editor& editor,Id expectedRevision,
                                std::span<const Binding> live) noexcept try {
    if(!wire::nonzero(project)) return {Error::invalidProject,{}};
    if(expectedRevision!=editor.revision()) return {Error::staleEdit,{}};
    const auto idx=wire::index(live);
    if(!idx) return {Error::invalidCatalog,{}};
    const auto checked=validate(editor.rate(),editor.clips(),idx->stamps);
    if(checked!=Status::ok) return {checked==Status::sourceUnavailable?Error::changedSource:Error::invalidLayout,{}};
    Bytes bytes; bytes.reserve(wire::header+wire::row*editor.clips().size()+wire::trailer);
    wire::put(bytes,wire::magic);wire::number(bytes,wire::version,4);wire::put(bytes,project);
    wire::number(bytes,editor.rate(),4);wire::number(bytes,editor.clips().size(),4);
    for(const auto& c:editor.clips()) {
        const auto b=std::ranges::lower_bound(live,c.source.take,{},[](const Binding& x){return x.current.take;});
        wire::put(bytes,b->key);wire::number(bytes,b->publishedVersion,8);
        wire::put(bytes,b->rawPcm);wire::put(bytes,b->wetPcm);
        wire::number(bytes,c.source.firstFrame,8);wire::number(bytes,c.source.frames,8);
        wire::number(bytes,c.id,8);wire::number(bytes,c.sourceRange.begin,8);
        wire::number(bytes,c.sourceRange.end,8);wire::number(bytes,c.timelineBegin,8);
    }
    const auto sum=wire::checksum(bytes);wire::put(bytes,sum);
    return {Error::none,std::move(bytes)};
} catch(...) {return {Error::limit,{}};}

// Always creates a fresh editor lifetime. Discard outstanding gestures/tickets
// tied to the previous editor when installing this result. A failed load has
// no editor, does not change any live state, and never invokes host file I/O.
[[nodiscard]] inline Loaded load(const Key& expectedProject,std::span<const std::uint8_t> bytes,
                                 std::span<const Binding> live) noexcept try {
    if(!wire::nonzero(expectedProject)) return {Error::invalidProject,{}};
    if(bytes.size()>wire::maxBytes) return {Error::limit,{}};
    if(bytes.size()<wire::header+wire::trailer) return {Error::badFormat,{}};
    wire::Cursor r{bytes.first(bytes.size()-wire::trailer)};
    if(r.get<8>()!=wire::magic) return {Error::badFormat,{}};
    if(r.number(4)!=wire::version) return {Error::unsupportedVersion,{}};
    if(r.get<16>()!=expectedProject) return {Error::wrongProject,{}};
    const auto rate=static_cast<unsigned>(r.number(4)); const auto count=r.number(4);
    if(count>maxClips) return {Error::limit,{}};
    if(r.left.size()!=count*wire::row) return {Error::badFormat,{}};
    if(!timeline::detail::knownRate(rate)) return {Error::invalidLayout,{}};
    const auto sum=wire::checksum(bytes.first(bytes.size()-wire::trailer));
    if(!std::ranges::equal(sum,bytes.last(wire::trailer))) return {Error::checksum,{}};
    const auto idx=wire::index(live);
    if(!idx) return {Error::invalidCatalog,{}};
    std::vector<Clip> clips;clips.reserve(static_cast<std::size_t>(count));
    for(std::uint64_t i=0;i<count;++i) {
        const auto key=r.get<16>();const auto version=r.number(8);
        const auto raw=r.get<32>(),wet=r.get<32>();
        const auto first=r.number(8),frames=r.number(8);
        const auto id=r.number(8),begin=r.number(8),end=r.number(8),placement=r.number(8);
        const auto b=std::ranges::lower_bound(idx->byKey,key,{},&Binding::key);
        if(b==idx->byKey.end()||(*b)->key!=key) return {Error::missingSource,{}};
        const auto& bound=**b;
        if(version!=bound.publishedVersion||raw!=bound.rawPcm||wet!=bound.wetPcm||
           rate!=bound.current.rate||first!=bound.current.firstFrame||frames!=bound.current.frames)
            return {Error::changedSource,{}};
        clips.push_back({id,bound.current,{begin,end},placement});
    }
    if(validate(rate,clips,idx->stamps)!=Status::ok) return {Error::invalidLayout,{}};
    auto restored=Editor::create(rate,clips,idx->stamps);
    if(!restored) return {Error::limit,{}};
    return {Error::none,std::move(restored)};
} catch(...) {return {Error::limit,{}};}
// For a caller-opened *regular* metadata file (not a live stream): inspect the
// fixed header and declared count before allocating the bounded body. Read one
// byte past the declared envelope to reject trailing data without slurping it.
[[nodiscard]] inline Loaded loadFile(const Key& expectedProject,std::istream& in,
                                     std::span<const Binding> live) noexcept try {
    if(!wire::nonzero(expectedProject)) return {Error::invalidProject,{}};
    std::array<std::uint8_t,wire::header> header{};
    if(!in.read(reinterpret_cast<char*>(header.data()),static_cast<std::streamsize>(header.size())))
        return {Error::badFormat,{}};
    wire::Cursor cursor{header};
    if(cursor.get<8>()!=wire::magic) return {Error::badFormat,{}};
    if(cursor.number(4)!=wire::version) return {Error::unsupportedVersion,{}};
    if(cursor.get<16>()!=expectedProject) return {Error::wrongProject,{}};
    if(!timeline::detail::knownRate(static_cast<unsigned>(cursor.number(4)))) return {Error::invalidLayout,{}};
    const auto count=cursor.number(4);
    if(count>maxClips) return {Error::limit,{}};
    const auto tail=static_cast<std::size_t>(count)*wire::row+wire::trailer;
    Bytes bytes(header.size()+tail);
    std::copy(header.begin(),header.end(),bytes.begin());
    if(!in.read(reinterpret_cast<char*>(bytes.data()+header.size()),static_cast<std::streamsize>(tail)))
        return {Error::badFormat,{}};
    try {
        if(in.peek()!=std::char_traits<char>::eof() || in.bad()) return {Error::badFormat,{}};
    } catch(const std::ios_base::failure&) {
        // A file with eofbit enabled in its exception mask throws on a clean
        // peek at the exact end. Never treat badbit or non-EOF as success.
        if(in.bad() || !in.eof()) return {Error::badFormat,{}};
    }
    return load(expectedProject,bytes,live);
} catch(const std::ios_base::failure&) {return {Error::badFormat,{}};}
  catch(...) {return {Error::limit,{}};}

// Writes only to caller-provided exclusive staging. Failure may leave a
// PARTIAL stage: close/discard it; never rename or publish it. Success is not
// a durability guarantee. The host must close/check, revalidate project/media
// generation, then use its platform's no-clobber commit. Never pass a source
// WAV, a public target stream, or an existing project opened for truncation.
[[nodiscard]] inline bool writeToUnpublishedStage(const Saved& saved,std::ostream& stage) noexcept try {
    if(saved.error!=Error::none || saved.bytes.size()<wire::header+wire::trailer ||
       saved.bytes.size()>wire::maxBytes) return false;
    return bool(stage.write(reinterpret_cast<const char*>(saved.bytes.data()),
                            static_cast<std::streamsize>(saved.bytes.size())));
} catch(...) {return false;}
} // namespace voxgleam::timeline::document
