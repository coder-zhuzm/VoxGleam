#pragma once
// Pure dry-run engine for the local MCP adapter. Keep report shape aligned
// with apps/cli/suggestion_review.cpp: no path, raw suggestion, or Apply data.
#include "core/recommend/suggestion.hpp"
#include <array>
#include <iomanip>
#include <locale>
#include <sstream>
#include <string>
#include <string_view>

namespace voxgleam::suggestion_mcp {
namespace review=voxgleam::recommend::suggestion;
inline constexpr std::string_view baselineName="neutral-v1";
inline constexpr std::size_t suggestionLimit=4096;

struct Inspection {
    bool ok{};
    std::string report; // fixed JSON diff on success; fixed reason token on failure
};

inline const char* reason(review::Error e) noexcept {
    using E=review::Error;
    switch (e) {
        case E::tooLarge: return "too_large";
        case E::syntax: return "invalid_syntax";
        case E::unsupportedVersion: return "unsupported_schema";
        case E::forbidden: return "forbidden_field";
        case E::duplicate: return "duplicate_field";
        case E::outOfRange: return "out_of_range";
        default: return "not_reviewable";
    }
}

inline Inspection inspect(std::string_view text) {
    if (text.size()>suggestionLimit) return {false,"too_large"};
    // This isolated object is never synchronized with any live application.
    constexpr dsp::Params baseline{};
    review::Target target{baseline,review::Transport::stopped,review::Transport::stopped,1};
    review::Review validator(target);
    const auto stage=validator.stage(text);
    const bool unchanged=stage.error==review::Error::noChange;
    if (!unchanged && (stage.error!=review::Error::ok || !stage.preview))
        return {false,reason(stage.error)};

    const auto& before=unchanged?baseline:stage.preview->before;
    const auto& after=unchanged?baseline:stage.preview->after;
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out<<"{\"schemaVersion\":1,\"kind\":\"offline-suggestion-dry-run\","
         "\"baseline\":\"neutral-v1\",\"projectBound\":false,\"applied\":false,\"changes\":[";
    bool first=true;
    const auto number=[&](double x,bool nullWhenOff) {
        if (x==0 && nullWhenOff) out<<"null";
        else out<<std::fixed<<std::setprecision(6)<<x;
    };
    const auto add=[&](std::string_view key,double from,double to,bool nullWhenOff=false) {
        if (from==to) return;
        if (!first) out<<',';
        first=false;
        out<<"{\"parameter\":\""<<key<<"\",\"before\":";
        number(from,nullWhenOff);
        out<<",\"after\":";
        number(to,nullWhenOff);
        out<<'}';
    };
    add("hpfHz",before.hpfHz,after.hpfHz,true);
    constexpr std::array<std::string_view,2> hz{"eq[0].hz","eq[1].hz"};
    constexpr std::array<std::string_view,2> q{"eq[0].q","eq[1].q"};
    constexpr std::array<std::string_view,2> db{"eq[0].db","eq[1].db"};
    for (std::size_t i=0;i<before.eq.size();++i) {
        add(hz[i],before.eq[i].hz,after.eq[i].hz);
        add(q[i],before.eq[i].q,after.eq[i].q);
        add(db[i],before.eq[i].db,after.eq[i].db);
    }
    add("comp.thresholdDbfs",before.comp.thresholdDbfs,after.comp.thresholdDbfs);
    add("comp.ratio",before.comp.ratio,after.comp.ratio);
    add("comp.attackMs",before.comp.attackMs,after.comp.attackMs);
    add("comp.releaseMs",before.comp.releaseMs,after.comp.releaseMs);
    add("deEss.hz",before.deEss.hz,after.deEss.hz);
    add("deEss.maxReductionDb",before.deEss.maxReductionDb,after.deEss.maxReductionDb);
    out<<"]}";
    return {true,out.str()};
}
} // namespace voxgleam::suggestion_mcp
