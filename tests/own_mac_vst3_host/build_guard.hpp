#pragma once
#include <juce_cryptography/juce_cryptography.h>
#include "own-mac-vst3-bundle.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <iterator>
#include <string_view>

namespace voxgleam::lab::mac {
namespace fs=std::filesystem;
inline juce::String pathText(const fs::path& path) {
    const auto text=path.u8string();
    return juce::String::fromUTF8(reinterpret_cast<const char*>(text.c_str()));
}

inline bool fixedFile(const fs::path& path,std::uint64_t n,std::string_view sha) {
    constexpr auto maxBytes=256u*1024u*1024u;
    if (!path.is_absolute() || path!=fs::canonical(path) ||
        !fs::is_regular_file(fs::symlink_status(path)) || !n || n>maxBytes ||
        fs::file_size(path)!=n || sha.size()!=64 ||
        !std::all_of(sha.begin(),sha.end(),[](char c) {
            return (c>='0' && c<='9') || (c>='a' && c<='f');
        })) return false;
    auto stream=juce::File(pathText(path)).createInputStream();
    if (!stream) return false;
    const auto bytes=static_cast<juce::int64>(n);
    return juce::SHA256(*stream,bytes).toHexString()==
               juce::String::fromUTF8(sha.data(),static_cast<int>(sha.size())) &&
           stream->getPosition()==bytes && stream->isExhausted();
}

// Fixed absolute build artefact and all of its bytes, not a runtime catalog.
// Only the known macOS bundle directories and generated roster are examined;
// no symlinks, fallback paths, dependency scans or package-name matching.
// Both processes require a local build tree owned by the lab; these checks
// are not a security sandbox or a defence against hostile same-user races.
inline bool fixedBundle(const fs::path& chosen) {
    const fs::path expected(vgLabBuild::bundle);
    if (chosen!=expected || !chosen.is_absolute() || chosen.filename()!="VoxGleam.vst3" ||
        !fs::is_directory(fs::symlink_status(chosen)) || fs::canonical(chosen)!=chosen) return false;
    std::array<bool,std::size(vgLabBuild::members)> seen{};
    auto binarySeen=false,plistSeen=false;
    for (const auto& entry:fs::recursive_directory_iterator(chosen)) {
        const auto kind=entry.symlink_status();
        if (fs::is_symlink(kind)) return false;
        const auto relative=entry.path().lexically_relative(chosen);
        if (fs::is_directory(kind)) {
            if (relative!="Contents" && relative!="Contents/MacOS" && relative!="Contents/Resources" &&
                relative!="Contents/_CodeSignature") return false;
            continue;
        }
        if (!fs::is_regular_file(kind)) return false;
        bool matched=false;
        for (std::size_t n=0;n<seen.size();++n) {
            const auto& member=vgLabBuild::members[n];
            if (relative!=fs::path(member.path)) continue;
            if (seen[n] || !fixedFile(entry.path(),member.bytes,member.sha256)) return false;
            binarySeen|=relative==fs::path(vgLabBuild::binaryRelative) &&
                std::string_view(member.sha256)==vgLabBuild::binarySha256;
            plistSeen|=relative=="Contents/Info.plist" &&
                std::string_view(member.sha256)==vgLabBuild::plistSha256;
            seen[n]=matched=true;
            break;
        }
        if (!matched) return false;
    }
    return binarySeen && plistSeen && std::all_of(seen.begin(),seen.end(),[](bool found){return found;});
}
}
