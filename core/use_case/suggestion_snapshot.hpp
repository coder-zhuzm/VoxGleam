#pragma once

// Standalone portable copy of an explicitly accepted offline draft. Never
// writes a live target, re-imports a file, or exports audio/project state.
#include "core/recommend/suggestion.hpp"
#include "core/use_case/publish.hpp"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>

namespace voxgleam::app::suggestion_snapshot {

namespace fs=std::filesystem;
namespace review=voxgleam::recommend::suggestion;
enum class Result { saved, cancelled, stale, invalidName, alreadyExists, failed };

inline bool isCurrent(const review::Target& target,const review::Ticket& lastExplicitlyApplied) noexcept {
    return lastExplicitlyApplied && target.recording==review::Transport::stopped &&
           target.streaming==review::Transport::stopped &&
           lastExplicitlyApplied->revision<(std::numeric_limits<std::uint64_t>::max)() &&
           target.revision==lastExplicitlyApplied->revision+1 &&
           target.params==lastExplicitlyApplied->after &&
           target.params.outputDb==lastExplicitlyApplied->before.outputDb;
}

class AcceptedDraft final {
public:
    // Caller always supplies the review UI's *applied* ticket, never the
    // pending preview or the pasted text. Only public whitelist fields leave.
    [[nodiscard]] static std::optional<AcceptedDraft> capture(const review::Target& target,
                                               const review::Ticket& lastExplicitlyApplied) {
        if (!isCurrent(target,lastExplicitlyApplied) || !dsp::valid(target.params)) return {};
        const auto& p=target.params;
        std::ostringstream out;
        out.imbue(std::locale::classic());
        out<<std::fixed<<std::setprecision(6);
        out<<"{\n  \"schemaVersion\": 1,\n  \"params\": {\n    \"hpfHz\": ";
        if (p.hpfHz==0) out<<"null"; else out<<p.hpfHz;
        for (std::size_t idx=0;idx<p.eq.size();++idx) {
            const auto& eq=p.eq[idx];
            out<<",\n    \"eq["<<idx<<"].hz\": "<<eq.hz
               <<",\n    \"eq["<<idx<<"].q\": "<<eq.q
               <<",\n    \"eq["<<idx<<"].db\": "<<eq.db;
        }
        out<<",\n    \"comp.thresholdDbfs\": "<<p.comp.thresholdDbfs
           <<",\n    \"comp.ratio\": "<<p.comp.ratio
           <<",\n    \"comp.attackMs\": "<<p.comp.attackMs
           <<",\n    \"comp.releaseMs\": "<<p.comp.releaseMs
           <<",\n    \"deEss.hz\": "<<p.deEss.hz
           <<",\n    \"deEss.maxReductionDb\": "<<p.deEss.maxReductionDb
           <<"\n  }\n}\n";
        auto json=out.str();

        // Refuse silently rounding values not representable by the existing
        // v1 paste schema; never save a different set than was approved.
        dsp::Params roundTrip;
        roundTrip.outputDb=p.outputDb;
        if (review::detail::Reader(json,review::detail::Reader::Coverage::completeTone)
                .read(roundTrip)!=review::Error::ok || roundTrip!=p) return {};
        return AcceptedDraft(lastExplicitlyApplied,std::move(json));
    }

    [[nodiscard]] bool current(const review::Target& target,const review::Ticket& ticket) const noexcept {
        return ticket_==ticket && isCurrent(target,ticket);
    }
    [[nodiscard]] std::string_view json() const noexcept { return json_; }

    // Explicit local clipboard handoff only; no file or clipboard access
    // here. The wrapper is intentionally not a valid applicable suggestion.
    // Values are a tone-only snapshot, not proof of project/reply provenance.
    [[nodiscard]] std::optional<std::string> forAgentContext(const review::Target& target,
                    const review::Ticket& ticket,review::Consent decision) const {
        if (decision!=review::Consent::confirmedLocally || !current(target,ticket)) return {};
        std::string payload=R"({"schemaVersion":1,"kind":"offline-draft-context","applicable":false,"guidance":"Snapshot of the approved local draft. Use with the user's measured features; suggest only necessary changes in a separate v1 suggestion. This is not project state or authority to apply.","draft":)";
        payload+=json_;
        payload+='}';
        return payload;
    }

private:
    AcceptedDraft(review::Ticket ticket,std::string json) noexcept :
        ticket_(std::move(ticket)),json_(std::move(json)) {}
    const review::Ticket ticket_;
    const std::string json_;
};

inline bool isNewJsonName(const fs::path& path) {
    if (!path.is_absolute() || path.filename().empty() || path.stem().empty()) return false;
    const auto filename=path.filename().native();
    if (filename.find(static_cast<fs::path::value_type>(':'))!=fs::path::string_type::npos)
        return false; // No alternate data streams or special colon aliases.
    auto ext=path.extension().native();
    if (ext.size()!=5 || ext[0]!='.') return false;
    for (auto& ch:ext) if (ch>='A' && ch<='Z') ch=static_cast<fs::path::value_type>(ch-'A'+'a');
    // Never accept Windows UNC/device paths (which can imply SMB and special
    // devices) or POSIX double-slash aliases. No URL enters this API.
    const auto& raw=path.native();
    if (raw.size()>1 && (raw[0]=='/' || raw[0]=='\\') && (raw[1]=='/' || raw[1]=='\\')) return false;
    return ext[1]=='j' && ext[2]=='s' && ext[3]=='o' && ext[4]=='n';
}

template <typename StillCurrent>
[[nodiscard]] Result saveNew(const fs::path& chosen,const AcceptedDraft& snapshot,StillCurrent&& stillCurrent) {
    if (chosen.empty()) return Result::cancelled;
    try {
        if (!isNewJsonName(chosen)) return Result::invalidName;
        if (!stillCurrent()) return Result::stale;
        if (voxgleam::app::detail::existsEntry(chosen)) return Result::alreadyExists;
        // Reuse the existing private sibling staging and no-replace publish;
        // no temp bytes linger on ordinary cancellation/error. Publish just
        // this one JSON file, not the staging directory.
        voxgleam::app::detail::Batch stage(chosen,false);
        const auto temporary=stage.create("approved-suggestion.json");
        {
            std::ofstream file(temporary,std::ios::binary|std::ios::out);
            file.exceptions(std::ios::badbit|std::ios::failbit);
            const auto bytes=snapshot.json();
            file.write(bytes.data(),static_cast<std::streamsize>(bytes.size()));
            file.close();
        }
        if (!stillCurrent()) return Result::stale;
        voxgleam::app::detail::renameNoReplace(temporary,chosen);
        return Result::saved;
    } catch (...) {
        // Treat an existing leaf (including a broken symlink) as an explicit
        // no-replace refusal without exposing path/error details.
        try { if (voxgleam::app::detail::existsEntry(chosen)) return Result::alreadyExists; }
        catch (...) {}
        return Result::failed;
    }
}

} // namespace voxgleam::app::suggestion_snapshot
