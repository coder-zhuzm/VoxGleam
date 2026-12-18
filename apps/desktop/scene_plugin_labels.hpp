#pragma once
#include "core/rack/scene.hpp"
#include <juce_core/juce_core.h>
#include <algorithm>
#include <cstdint>
#include <tuple>
#include <vector>

namespace desktop::plugin_labels {
// Present the stored exact identity, not a filename, publisher or resolution result.
inline juce::String exactIdentity(const voxgleam::rack::scene::PluginKey& key) {
    const auto hex=[](const auto& bytes) {
        juce::String result;
        for (auto byte:bytes) result+=juce::String::toHexString(static_cast<int>(byte)).paddedLeft('0',2);
        return result;
    };
    return "UID: "+hex(key.uid)+"\nSHA-256: "+hex(key.sha256);
}

struct Row {
    voxgleam::rack::scene::PluginKey key;
    juce::String name;
};

// Stable presentation only. Never use this truncated label as a key,
// fingerprint, approval, or a replacement for exact inventory resolution.
inline std::uint64_t labelCode(const voxgleam::rack::scene::PluginKey& key) noexcept {
    std::uint64_t code=14695981039346656037ull;
    for (auto byte:key.uid) code=(code^byte)*1099511628211ull;
    for (auto byte:key.sha256) code=(code^byte)*1099511628211ull;
    return code;
}

inline std::vector<juce::String> disambiguate(const std::vector<Row>& rows) {
    std::vector<juce::String> codes,shown;
    codes.reserve(rows.size());
    shown.reserve(rows.size());
    for (const auto& row:rows) {
        const auto code=labelCode(row.key);
        codes.push_back(juce::String::toHexString(static_cast<int>(code>>48)).paddedLeft('0',4)+
                        juce::String::toHexString(static_cast<int>((code>>32)&0xffff)).paddedLeft('0',4)+
                        juce::String::toHexString(static_cast<int>((code>>16)&0xffff)).paddedLeft('0',4)+
                        juce::String::toHexString(static_cast<int>(code&0xffff)).paddedLeft('0',4));
    }
    for (std::size_t i=0;i<rows.size();++i) {
        const auto& row=rows[i];
        int digits=0,rank=1;
        bool fullCollision=false;
        for (std::size_t j=0;j<rows.size();++j) {
            if (i==j || !row.name.equalsIgnoreCase(rows[j].name)) continue;
            // Most duplicates need just six characters. Find a distinguishing
            // prefix of the display code, independent of inventory order.
            int d=6;
            while (d<16 && codes[i].substring(0,d)==codes[j].substring(0,d)) d+=2;
            digits=(std::max)(digits,d);
            if (codes[i]==codes[j]) {
                fullCollision=true;
                if (std::tie(rows[j].key.uid,rows[j].key.sha256)<std::tie(row.key.uid,row.key.sha256)) ++rank;
            }
        }
        auto name=row.name;
        if (digits) name+=juce::String::fromUTF8(" · ")+codes[i].substring(0,digits);
        if (fullCollision) name+="-"+juce::String(rank);
        shown.push_back(std::move(name));
    }
    return shown;
}
}
