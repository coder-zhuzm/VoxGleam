#pragma once
#include "core/rack/scene.hpp"
#include "core/use_case/publish.hpp"
#include <bit>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <type_traits>

// Local file worker only. A backup is private data: an opaque plugin state
// could contain paths or other private content. No upload, discovery or load.
// Format v1: VGSC, version u32, current scene, named library, CRC32 u32.
// Integers and IEEE-754 values are little endian; no raw object layout.
namespace voxgleam::rack::scene::archive {
constexpr std::size_t maxBytes=maxStateBytes+64*1024;
struct Invalid : std::runtime_error { using std::runtime_error::runtime_error; };

namespace detail {
static_assert(sizeof(float)==4 && sizeof(double)==8 &&
              std::numeric_limits<float>::is_iec559 && std::numeric_limits<double>::is_iec559);
inline std::uint32_t checksum(std::span<const std::uint8_t> data) noexcept {
    std::uint32_t crc=0xffffffffu;
    for (auto byte:data) {
        crc^=byte;
        for (unsigned i=0;i<8;++i) crc=(crc>>1)^((crc&1u) ? 0xedb88320u : 0u);
    }
    return ~crc; // Damage check only; not a signature.
}
struct Writer {
    Bytes out;
    void byte(std::uint8_t value) { out.push_back(value); }
    void number(std::uint32_t v) {
        for (unsigned n=0;n<32;n+=8) byte(static_cast<std::uint8_t>(v>>n));
    }
    void value(bool b) { byte(b?1:0); }
    void value(float v) { number(std::bit_cast<std::uint32_t>(v)); }
    void value(double v) {
        auto bits=std::bit_cast<std::uint64_t>(v);
        number(static_cast<std::uint32_t>(bits));
        number(static_cast<std::uint32_t>(bits>>32));
    }
    template<class T> void block(const T& v,std::size_t) {
        number(static_cast<std::uint32_t>(v.size()));
        out.insert(out.end(),v.begin(),v.end());
    }
};
struct Reader {
    std::span<const std::uint8_t> in;
    std::uint8_t byte() {
        if (in.empty()) throw Invalid("truncated scene");
        auto v=in.front();
        in=in.subspan(1);
        return v;
    }
    std::uint32_t number() {
        std::uint32_t v=0;
        for (unsigned n=0;n<32;n+=8) v|=std::uint32_t(byte())<<n;
        return v;
    }
    void value(bool& b) {
        auto v=byte();
        if (v>1) throw Invalid("invalid scene flag");
        b=v!=0;
    }
    void value(float& v) { v=std::bit_cast<float>(number()); }
    void value(double& v) {
        const auto lo=std::uint64_t(number());
        v=std::bit_cast<double>(lo|(std::uint64_t(number())<<32));
    }
    template<class T> void block(T& v,std::size_t limit) {
        const auto n=number();
        if (n>limit || n>in.size()) throw Invalid("invalid scene block size");
        v.assign(in.begin(),in.begin()+n);
        in=in.subspan(n);
    }
};

// Single field order for both directions. Never persist an armed flag,
// endpoint, file path, module allow-list, transport state or reported latency.
template<class IO,class S> void fields(IO& io,S& s) {
    constexpr bool reading=std::is_same_v<IO,Reader>;
    const auto values=[&](auto&... vs){ (io.value(vs),...); };
    for (auto* strip:{&s.mic,&s.backing}) values(strip->gain,strip->mute,strip->solo);
    values(s.mainGain,s.mainMute);
    auto& g=s.gate;
    values(g.enabled,g.thresholdDb,g.rangeDb,g.attackMs,g.holdMs,g.releaseMs);
    auto& fx=s.effects;
    values(fx.hpfHz);
    for (auto& band:fx.eq) values(band.hz,band.q,band.db);
    for (auto& band:s.extraEq) values(band.hz,band.q,band.db);
    auto& c=fx.comp;
    values(c.thresholdDbfs,c.ratio,c.attackMs,c.releaseMs);
    values(fx.deEss.hz,fx.deEss.maxReductionDb,fx.outputDb);
    auto& cfg=s.sendSettings;
    if constexpr (reading) cfg.delayMs=io.number();
    else io.number(cfg.delayMs);
    values(cfg.delayFeedback,cfg.roomFeedback,s.sends.enabled,s.sends.delay,s.sends.room);
    for (auto& slot:s.slots) {
        bool present=slot.has_value();
        values(present);
        if (!present) continue;
        if constexpr (reading) slot.emplace();
        const auto fixed=[&](auto& bytes) {
            for (auto& b:bytes) {
                if constexpr (reading) b=io.byte();
                else io.byte(b);
            }
        };
        fixed(slot->key.uid);
        fixed(slot->key.sha256);
        values(slot->bypass);
        io.block(slot->state,maxSlotBytes);
    }
}
} // namespace detail

inline Bytes encode(const Snapshot& source) {
    if (!validate(source)) throw Invalid("invalid scene snapshot");
    detail::Writer w;
    w.number(0x43534756u);
    w.number(1);
    detail::fields(w,source.current);
    w.number(static_cast<std::uint32_t>(source.users.size()));
    for (const auto& u:source.users) {
        w.block(u.name,maxNameBytes);
        detail::fields(w,u.scene);
    }
    w.number(detail::checksum(w.out));
    if (w.out.size()>maxBytes) throw Invalid("scene backup too large");
    return std::move(w.out);
}
inline Snapshot decode(std::span<const std::uint8_t> data) {
    if (data.size()<16 || data.size()>maxBytes) throw Invalid("invalid scene backup size");
    detail::Reader r{data.first(data.size()-4)};
    if (r.number()!=0x43534756u || r.number()!=1) throw Invalid("unknown scene format");
    if (detail::Reader{data.last(4)}.number()!=detail::checksum(data.first(data.size()-4)))
        throw Invalid("damaged scene backup");
    Snapshot result;
    detail::fields(r,result.current);
    const auto n=r.number();
    if (n>maxUserScenes) throw Invalid("too many scenes");
    result.users.resize(n);
    for (auto& u:result.users) {
        r.block(u.name,maxNameBytes);
        detail::fields(r,u.scene);
    }
    if (!r.in.empty() || !validate(result)) throw Invalid("invalid scene backup");
    return result;
}

namespace fs=std::filesystem;
// The caller owns an existing private root directory, not writable by other
// parties. Only fixed names below it; never derive paths from scene labels.
// This is not a sandbox against a hostile local process racing path checks.
inline fs::path folder(const fs::path& root,std::string_view key) {
    if (key.empty() || key.size()>64 || !std::all_of(key.begin(),key.end(),[](char c) {
        return (c>='a' && c<='z') || (c>='A' && c<='Z') ||
               (c>='0' && c<='9') || c=='-' || c=='_';
    })) throw Invalid("invalid backup key");
    if (!root.is_absolute() || !fs::is_directory(fs::symlink_status(root)))
        throw Invalid("invalid backup root");
    return fs::canonical(root)/("vg-scenes-"+std::string(key));
}
inline void writeBackup(app::detail::Batch& transaction,const Snapshot& s,std::stop_token stop) {
    app::detail::checkpoint(stop);
    const auto bytes=encode(s);
    app::detail::checkpoint(stop);
    std::ofstream file;
    file.exceptions(std::ios::failbit|std::ios::badbit);
    file.open(transaction.create("bank.vgsc"),std::ios::binary|std::ios::out);
    file.write(reinterpret_cast<const char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()));
    file.close();
    app::detail::checkpoint(stop);
}
inline void backup(const fs::path& root,std::string_view key,const Snapshot& s,std::stop_token stop={}) {
    app::detail::checkpoint(stop);
    app::detail::Batch transaction(folder(root,key),false);
    writeBackup(transaction,s,stop);
    transaction.publish(stop);
}
inline Snapshot readBackup(const fs::path& root,std::string_view key) {
    const auto dir=folder(root,key);
    const auto path=dir/"bank.vgsc";
    if (!fs::is_directory(fs::symlink_status(dir)) || !fs::is_regular_file(fs::symlink_status(path)))
        throw Invalid("expected local scene backup");
    const auto n=fs::file_size(path);
    if (n<16 || n>maxBytes) throw Invalid("invalid scene backup size");
    Bytes bytes(static_cast<std::size_t>(n));
    std::ifstream file(path,std::ios::binary);
    if (!file.read(reinterpret_cast<char*>(bytes.data()),static_cast<std::streamsize>(n)) ||
        file.peek()!=std::char_traits<char>::eof() || file.bad())
        throw Invalid("incomplete or changing scene backup");
    return decode(bytes);
}
}
