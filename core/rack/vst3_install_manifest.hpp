#pragma once
#include "core/rack/vst3_file_identity.hpp"
#include <charconv>
#include <istream>
#include <string_view>

namespace voxgleam::rack::scan::install {
using identity::BuildRoster;
using identity::Digest;
using identity::File;
using identity::Layout;
using identity::Role;
using Source=std::array<std::uint8_t,20>;
using Version=std::array<std::uint16_t,3>;
constexpr std::size_t manifestLimit=4096;
constexpr std::uint64_t workerLimit=16ull*1024*1024;

// All fields come from the independent reviewed build/deployment owner.
// Never construct this from the manifest itself or a sibling checksum file.
struct Anchor {
    Layout layout;
    Version version;
    Source source;
    Digest build;           // opaque identity for one build, not just a commit
    Digest manifestSha256;  // digest over the whole canonical manifest
};

struct WorkerDeclaration {
    std::string_view packageRelativePath;
    File expectedImage;
    Digest declaredInManifestSha256; // keep this binding if the declaration is passed separately
}; // Declared bytes only: not attested, measured, loadable, or approved.

namespace detail {
struct Names {
    std::string_view target,packageRelativeBundle,packageRelativeWorker;
};
inline constexpr Names windows{"windows-x64","plugins/VoxGleam.vst3","tools/voxgleam-vst3-scan-worker.exe"};
inline constexpr Names mac{"macos27-arm64","VoxGleam.app/Contents/PlugIns/VoxGleam.vst3",
                           "VoxGleam.app/Contents/Helpers/voxgleam-vst3-scan-worker"};
inline constexpr std::array<std::string_view,4> roles{"binary","plist","pkg-info","code-resources"};

inline const Names* names(Layout layout) noexcept {
    switch (layout) {
        case Layout::windowsX64Own: return &windows;
        case Layout::macArm64Own: return &mac;
    }
    return nullptr;
}

template<class Bytes>
inline bool nonzero(const Bytes& bytes) noexcept {
    return std::any_of(bytes.begin(),bytes.end(),[](auto c){return c!=0;});
}
template<std::size_t N>
inline std::optional<std::array<std::uint8_t,N>> digest(std::string_view text) noexcept {
    if (text.size()!=2*N) return {};
    const auto digit=[](char c) {return c>='0' && c<='9'?c-'0':c>='a' && c<='f'?c-'a'+10:-1;};
    std::array<std::uint8_t,N> bytes{};
    for (std::size_t i=0;i<N;++i) {
        const auto high=digit(text[2*i]),low=digit(text[2*i+1]);
        if (high<0 || low<0) return {};
        bytes[i]=static_cast<std::uint8_t>(16*high+low);
    }
    return nonzero(bytes)?std::optional{bytes}:std::nullopt;
}
template<class Number>
inline std::optional<Number> decimal(std::string_view text) noexcept {
    if (text.empty() || (text.size()>1 && text.front()=='0') ||
        text.front()<'0' || text.front()>'9') return {};
    Number m{};
    const auto* end=text.data()+text.size();
    const auto parsed=std::from_chars(text.data(),end,m);
    if (parsed.ec!=std::errc{} || parsed.ptr!=end) return {};
    return m;
}
inline std::optional<Version> version(std::string_view text) noexcept {
    Version out{};
    for (std::size_t i=0;i<out.size();++i) {
        const auto dot=text.find('.');
        if ((dot==text.npos)!=(i+1==out.size())) return {};
        const auto number=decimal<std::uint16_t>(text.substr(0,dot));
        if (!number) return {};
        out[i]=*number;
        if (dot!=text.npos) text.remove_prefix(dot+1);
    }
    return out;
}

class Lines {
public:
    explicit Lines(std::string_view bytes):text_(bytes) {}
    std::string_view peek() const noexcept { return text_.substr(0,text_.find('\n')); }
    std::string_view take() noexcept {
        const auto row=peek();
        if (text_.empty()) return {};
        text_.remove_prefix(row.size()+1); // parse accepts only LF-terminated input
        return row;
    }
    std::string_view field(std::string_view label) noexcept {
        const auto row=take();
        if (!row.starts_with(label) || row.size()<=label.size() || row[label.size()]!=' ') return {};
        return row.substr(label.size()+1);
    }
    bool done() const noexcept { return text_.empty(); }
private:
    std::string_view text_;
};
template<std::size_t N>
inline std::optional<std::array<std::string_view,N>> fields(std::string_view row) noexcept {
    std::array<std::string_view,N> out{};
    for (std::size_t i=0;i<N;++i) {
        const auto sep=row.find(' ');
        if ((sep==row.npos)!=(i+1==N) || row.empty() || sep==0) return {};
        out[i]=row.substr(0,sep);
        if (sep!=row.npos) row.remove_prefix(sep+1);
    }
    return out;
}
inline std::optional<File> file(std::string_view build,std::string_view size,std::string_view sha,
                                const Digest& expectedBuild,std::uint64_t limit) noexcept {
    const auto measuredBuild=digest<32>(build);
    const auto length=decimal<std::uint64_t>(size);
    const auto expectedFile=digest<32>(sha);
    if (measuredBuild!=expectedBuild || !length || !*length || *length>limit || !expectedFile) return {};
    return File{*length,*expectedFile};
}
}

class LayoutManifest {
public:
    // Read exactly one explicitly supplied stream. No interpreted path,
    // network, scanner launch, engine load, or persistent approval.
    [[nodiscard]] static std::optional<LayoutManifest> read(std::istream& stream,const Anchor& anchor) try {
        std::array<char,manifestLimit+1> bytes{};
        if (!stream.good()) return {};
        stream.read(bytes.data(),static_cast<std::streamsize>(bytes.size()));
        if (stream.bad() || !stream.eof() || stream.gcount()<=0 ||
            static_cast<std::size_t>(stream.gcount())>manifestLimit) return {};
        return parse(std::string_view(bytes.data(),static_cast<std::size_t>(stream.gcount())),anchor);
    } catch (...) { return {}; }

    [[nodiscard]] static std::optional<LayoutManifest> parse(std::string_view bytes,const Anchor& anchor) try {
        const auto* names=detail::names(anchor.layout);
        if (!names || !detail::nonzero(anchor.source) || !detail::nonzero(anchor.build) ||
            !detail::nonzero(anchor.manifestSha256) || bytes.empty() || bytes.size()>manifestLimit ||
            bytes.back()!='\n') return {};
        recording::recovery::Sha256 hash;
        hash.update(std::span(bytes.data(),bytes.size()));
        if (detail::digest<32>(hash.digest())!=anchor.manifestSha256) return {};
        if (!std::all_of(bytes.begin(),bytes.end(),[](char c){return c=='\n' || (c>=' ' && c<='~');}))
            return {};

        detail::Lines lines(bytes);
        if (lines.take()!="VGINSTALL1" || lines.field("target")!=names->target ||
            detail::version(lines.field("version"))!=anchor.version ||
            detail::digest<20>(lines.field("source"))!=anchor.source ||
            detail::digest<32>(lines.field("build"))!=anchor.build ||
            lines.field("bundle")!=names->packageRelativeBundle) return {};

        BuildRoster roster{anchor.layout,{}};
        for (unsigned i=0;i<detail::roles.size();++i) {
            if (anchor.layout==Layout::windowsX64Own && i>0) break;
            const auto role=detail::roles[i];
            const auto entry=detail::fields<5>(lines.peek());
            if (!entry || (*entry)[0]!="part" || (*entry)[1]!=role) {
                if (i<=1) return {}; // exact binary and, on Mac, plist are mandatory
                continue;
            }
            roster.files[i]=detail::file((*entry)[2],(*entry)[3],(*entry)[4],anchor.build,
                                          i==0?identity::binaryLimit:identity::metadataLimit);
            if (!roster.files[i]) return {};
            lines.take();
        }
        const auto worker=detail::fields<5>(lines.take());
        if (!worker || (*worker)[0]!="worker" || (*worker)[1]!=names->packageRelativeWorker ||
            !lines.done()) return {};
        const auto workerImage=detail::file((*worker)[2],(*worker)[3],(*worker)[4],anchor.build,workerLimit);
        if (!workerImage || workerImage->sha256==roster[Role::binary]->sha256) return {};
        return LayoutManifest(*names,std::move(roster),*workerImage,anchor.manifestSha256);
    } catch (...) { return {}; }

    [[nodiscard]] const Digest& manifestSha256() const noexcept { return manifestSha256_; }
    [[nodiscard]] std::string_view bundleRelativePath() const noexcept { return names_->packageRelativeBundle; }
    [[nodiscard]] const BuildRoster& bundleRoster() const noexcept { return roster_; }

    // Consume separately. The bytes must be checked with a retained,
    // independently verified installed worker identity before any future launch.
    [[nodiscard]] WorkerDeclaration workerDeclaration() const noexcept {
        return {names_->packageRelativeWorker,workerImage_,manifestSha256_};
    }

private:
    LayoutManifest(const detail::Names& names,BuildRoster roster,File worker,Digest manifestSha)
        :names_(&names),roster_(std::move(roster)),workerImage_(worker),manifestSha256_(manifestSha) {}
    const detail::Names* names_;
    BuildRoster roster_;
    File workerImage_;
    Digest manifestSha256_;
};
}
