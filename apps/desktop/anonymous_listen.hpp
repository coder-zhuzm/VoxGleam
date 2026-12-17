#pragma once
#include "core/use_case/publish.hpp"
#include "core/use_case/wav.hpp"

namespace voxgleam::desktop::anonymous_listen {
namespace dd=voxgleam::app::detail;
namespace fs=std::filesystem;

// This is a view of one already-owned render session, not of arbitrary
// incoming WAVs. The caller supplies dimensions from its validated result.
struct Shape { unsigned tracks,rate; std::uint64_t frames; };

namespace detail {
inline void requireSession(const fs::path& p) {
    if (!p.is_absolute() || p.lexically_normal()!=p || !p.has_filename() ||
        fs::symlink_status(p).type()!=fs::file_type::directory)
        throw dd::Invalid("external audition session must be a local directory");
}
inline auto laneRevision(const fs::path& p) {
    if (fs::symlink_status(p).type()!=fs::file_type::regular || fs::hard_link_count(p)!=1)
        throw dd::Invalid("external audition WAV missing, nonregular or linked");
    return dd::metadata(p);
}
inline bool sameRevision(const voxgleam::app::SourceRevision& first,
                         const voxgleam::app::SourceRevision& last) {
    return first.fileBytes==last.fileBytes && first.lastWrite==last.lastWrite;
}
inline bool canonical(const std::array<unsigned char,56>& h, Shape shape, std::uint32_t bytes) {
    const auto* b=h.data();
    // Deliberately accept only the exact render layout from write_wav.
    // Unknown chunks could carry tags identifying the track.
    return dd::tag(b,"RIFF") && dd::u32(b+4)==48+bytes && dd::tag(b+8,"WAVEfmt ") &&
           dd::u32(b+16)==16 && dd::u16(b+20)==3 && dd::u16(b+22)==1 &&
           dd::u32(b+24)==shape.rate && dd::u32(b+28)==shape.rate*4 &&
           dd::u16(b+32)==4 && dd::u16(b+34)==32 &&
           dd::tag(b+36,"fact") && dd::u32(b+40)==4 && dd::u32(b+44)==shape.frames &&
           dd::tag(b+48,"data") && dd::u32(b+52)==bytes;
}
}

// Publishes a fresh Listen-<8..32 lowercase hex> child containing physical
// copies only. CLI manifest and preset paths are unchanged. Once published,
// these local copies remain on disk. This is not data access control: normal
// folder permissions apply, and we assume an owned stable session directory
// (no protection against concurrent hostile replacement of path ancestors).
inline fs::path publish(const fs::path& session, std::string_view suffix, Shape shape,
                        std::stop_token stop={}) {
    dd::checkpoint(stop);
    if (suffix.size()<8 || suffix.size()>32 ||
        suffix.find_first_not_of("0123456789abcdef")!=std::string_view::npos ||
        shape.tracks<2 || shape.tracks>4 || (shape.rate!=44100 && shape.rate!=48000) ||
        shape.frames==0 || shape.frames>std::uint64_t(shape.rate)*voxgleam::app::maxSelectionSeconds)
        throw dd::Invalid("invalid external audition parameters");
    detail::requireSession(session);
    const auto destination=session/("Listen-"+std::string(suffix));
    dd::Batch batch(destination,false);
    const auto dataBytes=static_cast<std::uint32_t>(shape.frames)*4;
    std::array<voxgleam::app::SourceRevision,4> revisions{};
    std::array<char,64*1024> bytes{};
    for (unsigned i=0;i<shape.tracks;++i) {
        dd::checkpoint(stop);
        const std::string name=std::string(1,static_cast<char>('A'+i))+".wav";
        const auto path=session/name;
        auto& before=revisions[i];
        before=detail::laneRevision(path);
        std::array<unsigned char,56> header{};
        if (before.fileBytes!=dataBytes+header.size())
            throw dd::Invalid("external audition WAV size does not match session");
        std::ifstream in(path,std::ios::binary);
        const auto* raw=reinterpret_cast<const char*>(header.data());
        if (!in.read(reinterpret_cast<char*>(header.data()),header.size()) ||
            !detail::canonical(header,shape,dataBytes))
            throw dd::Invalid("external audition WAV is not a canonical anonymous render");
        std::ofstream out(batch.create(name),std::ios::binary);
        out.exceptions(std::ios::failbit|std::ios::badbit);
        out.write(raw,header.size());
        for (std::uint32_t left=dataBytes;left;) {
            dd::checkpoint(stop);
            const auto n=std::min(left,static_cast<std::uint32_t>(bytes.size()));
            if (!in.read(bytes.data(),n)) throw dd::Invalid("external audition WAV became truncated");
            out.write(bytes.data(),n);
            left-=n;
        }
        if (in.peek()!=std::ifstream::traits_type::eof() || in.bad())
            throw dd::Invalid("external audition WAV has trailing bytes or is unreadable");
        out.close();
    }
    detail::requireSession(session);
    for (unsigned i=0;i<shape.tracks;++i) {
        dd::checkpoint(stop);
        const auto path=session/(std::string(1,static_cast<char>('A'+i))+".wav");
        if (!detail::sameRevision(revisions[i],detail::laneRevision(path)))
            throw dd::Invalid("external audition WAV changed during preparation");
    }
    batch.publish(stop);
    return destination;
}
} // namespace voxgleam::desktop::anonymous_listen
