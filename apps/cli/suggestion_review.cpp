// Optional local-only executable. No application/session, file picker, audio,
// external process or network integration. The only input is a user-preopened
// regular-file stdin; this program never accepts or resolves a path.
#include "core/recommend/suggestion.hpp"
#include <array>
#include <cstdint>
#include <cstdio>
#include <iomanip>
#include <locale>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <sys/stat.h>
#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#endif

namespace {
namespace review=voxgleam::recommend::suggestion;
namespace dsp=voxgleam::dsp;
constexpr std::size_t limit=4096; // Same upper bound as suggestion::Review.
constexpr std::string_view inputFlag="--review-saved-stdin";
constexpr std::string_view pairFlag="--review-paired-stdin";
constexpr std::string_view verifyFlag="--verify-saved-tone-stdin";
constexpr std::string_view baseFlag="--baseline";
constexpr std::string_view neutral="neutral-v1";
constexpr std::string_view snapshot="saved-tone-v1";
constexpr std::string_view formatFlag="--format", explainName="explain-v1", processingName="explain-v2";
enum Exit { success=0, usageError=2, badInput=3, rejected=4, writeFailed=5 };

void usage(std::FILE* file) {
    std::fputs("Usage: voxgleam-suggestion-review --review-saved-stdin --baseline neutral-v1"
               " < approved-local-suggestion.json\n"
               "       voxgleam-suggestion-review --review-paired-stdin --baseline saved-tone-v1"
               " < paired-input.txt\n"
               "       voxgleam-suggestion-review --verify-saved-tone-stdin"
               " < saved-tone.json\n"
               "Pair: a complete saved v1 tone JSON followed by one v1 proposal.\n"
               "Add --format explain-v1 for an explanation, or explain-v2 to flag settings-only changes.\n"
               "Read-only, offline parameter diff; no project or Apply authority.\n",file);
}
struct Stamp {
    std::uintmax_t size{},device{},inode{};
    std::intmax_t modified{},changed{};
    long modifiedNs{},changedNs{};
    bool operator==(const Stamp&) const=default;
};
bool inspectStdin(Stamp& s) {
#if defined(_WIN32)
    struct _stat64 f{};
    const auto descriptor=_fileno(stdin);
    if (descriptor<0 || _fstat64(descriptor,&f)!=0 || (f.st_mode&_S_IFMT)!=_S_IFREG) return false;
#elif defined(__APPLE__) || defined(__linux__)
    struct stat f{};
    const auto descriptor=fileno(stdin);
    if (descriptor<0 || fstat(descriptor,&f)!=0 || !S_ISREG(f.st_mode)) return false;
#else
    (void)s;
    return false; // Unknown platform does not become a general stdin reader.
#endif
#if defined(_WIN32) || defined(__APPLE__) || defined(__linux__)
    if (f.st_size<0) return false;
    s.size=static_cast<std::uintmax_t>(f.st_size);
    s.device=static_cast<std::uintmax_t>(f.st_dev);
    s.inode=static_cast<std::uintmax_t>(f.st_ino);
    s.modified=static_cast<std::intmax_t>(f.st_mtime);
    s.changed=static_cast<std::intmax_t>(f.st_ctime);
 #if defined(__APPLE__)
    s.modifiedNs=f.st_mtimespec.tv_nsec;
    s.changedNs=f.st_ctimespec.tv_nsec;
 #elif defined(__linux__)
    s.modifiedNs=f.st_mtim.tv_nsec;
    s.changedNs=f.st_ctim.tv_nsec;
 #endif
    return true;
#endif
}
bool allowExactBytes() {
#if defined(_WIN32)
    // Disable newline conversion and legacy byte EOF treatment.
    if (_setmode(_fileno(stdin),_O_BINARY)==-1) return false;
#endif
    return std::setvbuf(stdin,nullptr,_IONBF,0)==0 && std::ftell(stdin)==0;
}
const char* category(review::Error e) noexcept {
    using E=review::Error;
    switch(e) {
        case E::tooLarge: return "too_large";
        case E::syntax: return "invalid_syntax";
        case E::unsupportedVersion: return "unsupported_schema";
        case E::forbidden: return "forbidden_field";
        case E::duplicate: return "duplicate_field";
        case E::outOfRange: return "out_of_range";
        default: return "not_reviewable";
    }
}

// Separate only the two inputs in the user's already-open regular file.
// This scanner grants nothing: the closed reader checks both objects and
// the first is required to contain every known tone field.
std::optional<std::size_t> baselineEnd(std::string_view pair) noexcept {
    constexpr std::string_view whitespace=" \r\n\t";
    const auto first=pair.find_first_not_of(whitespace);
    if (first==std::string_view::npos || pair[first]!='{') return {};
    bool quoted=false;
    unsigned depth=0;
    for (auto i=first;i<pair.size() && i<limit;++i) {
        const auto c=pair[i];
        if (c=='\\') return {}; // Complete v1 baseline has no escaped keys/values.
        if (c=='"') { quoted=!quoted; continue; }
        if (quoted) continue;
        if (c=='{' && ++depth>2) return {};
        if (c=='}' && --depth==0) return i+1;
    }
    return {};
}

struct SavedTone {
    dsp::Params tone{};
    review::Error error=review::Error::syntax;
    review::Problem problem{};
};

SavedTone readBaseline(std::string_view bytes) noexcept {
    SavedTone checked;
    const auto first=bytes.find_first_not_of(" \r\n\t");
    // A saved snapshot is one bare object, just like the paired baseline.
    // Fences are accepted for proposals only, not for saved-tone input.
    if (first==std::string_view::npos || bytes[first]!='{') return checked;
    review::detail::Reader reader(bytes,review::detail::Reader::Coverage::completeTone);
    checked.error=reader.read(checked.tone);
    checked.problem=reader.problem(checked.error);
    return checked;
}

void writeChanges(std::ostream& out,const dsp::Params& before,const dsp::Params& after) {
    out<<'[';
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
    constexpr std::string_view eqHz[]={"eq[0].hz","eq[1].hz"};
    constexpr std::string_view eqQ[]={"eq[0].q","eq[1].q"};
    constexpr std::string_view eqDb[]={"eq[0].db","eq[1].db"};
    for (std::size_t i=0;i<before.eq.size();++i) {
        add(eqHz[i],before.eq[i].hz,after.eq[i].hz);
        add(eqQ[i],before.eq[i].q,after.eq[i].q);
        add(eqDb[i],before.eq[i].db,after.eq[i].db);
    }
    add("comp.thresholdDbfs",before.comp.thresholdDbfs,after.comp.thresholdDbfs);
    add("comp.ratio",before.comp.ratio,after.comp.ratio);
    add("comp.attackMs",before.comp.attackMs,after.comp.attackMs);
    add("comp.releaseMs",before.comp.releaseMs,after.comp.releaseMs);
    add("deEss.hz",before.deEss.hz,after.deEss.hz);
    add("deEss.maxReductionDb",before.deEss.maxReductionDb,after.deEss.maxReductionDb);
    out<<']';
}

std::string changes(const dsp::Params& before,const dsp::Params& after,std::string_view baseline) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out<<"{\"schemaVersion\":1,\"kind\":\"offline-suggestion-dry-run\","
         "\"baseline\":\""<<baseline<<"\",\"projectBound\":false,\"applied\":false,\"changes\":";
    writeChanges(out,before,after);
    out<<"}\n";
    return out.str();
}

enum class ExplainOutcome { preview, unchanged, rejected };

// Reader offsets are useful only as a line number in the selected document. Never
// serialize a rejected key/value or any excerpt of the input.
std::size_t inputLine(std::string_view input,const review::Problem& problem) noexcept {
    if (!problem.length || problem.offset>=input.size() || problem.length>input.size()-problem.offset)
        return 0;
    std::size_t line=1;
    for (std::size_t i=0;i<problem.offset;++i)
        if (input[i]=='\n' || (input[i]=='\r' && input[i+1]!='\n')) ++line;
    return line;
}
const char* hintFor(review::Error error,review::Hint hint) noexcept {
    using E=review::Error;
    if (hint==review::Hint::decimal) return "use_fixed_decimal";
    if (hint==review::Hint::eqNeedsFrequency) return "set_eq_frequency_or_zero_gain";
    switch (error) {
        case E::tooLarge: return "keep_proposal_within_4096_bytes";
        case E::syntax: return "use_one_v1_suggestion_object";
        case E::unsupportedVersion: return "use_schema_version_1";
        case E::forbidden: return "remove_fields_not_in_v1";
        case E::duplicate: return "remove_duplicate_keys";
        case E::outOfRange: return "use_allowed_parameter_range";
        default: return "recheck_original_suggestion";
    }
}

struct Explanation {
    ExplainOutcome outcome;
    const char* code; // Fixed tokens only, not text from the input.
    const char* hint;
    bool baselineProblem{};
    std::string_view inputText{};
    review::Problem problem{};
    const char* reason{}; // Optional, fixed category for a rejected saved baseline.
};
std::string explain(const dsp::Params& before,const dsp::Params& after,std::string_view baseline,
                    const Explanation& info,bool includeProcessing) {
    const bool preview=info.outcome==ExplainOutcome::preview;
    const bool unchanged=info.outcome==ExplainOutcome::unchanged;
    const bool settingsOnly=includeProcessing && preview && dsp::sameEffectiveSettings(before,after);
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out<<"{\"schemaVersion\":"<<(includeProcessing?2:1)
       <<",\"kind\":\"offline-suggestion-explanation\",\"baseline\":\""<<baseline
       <<"\",\"projectBound\":false,\"applied\":false,\"applicable\":false,\"status\":\""
       <<(preview?"preview":unchanged?"unchanged":"rejected")
       <<"\",\"validation\":{\"code\":\""<<info.code<<"\",\"input\":\""
       <<(info.baselineProblem?"baseline":"proposal")<<"\"";
    if (info.hint) out<<",\"hint\":\""<<info.hint<<"\"";
    const auto& p=info.problem;
    if (info.reason) out<<",\"reason\":\""<<info.reason<<"\"";
    if (auto line=inputLine(info.inputText,p)) out<<",\"line\":"<<line;
    // Reader::Problem.parameter only references fixed whitelist literals;
    // forbidden/duplicate keys have no parameter and cannot be echoed here.
    if (!p.parameter.empty()) {
        out<<",\"parameter\":\""<<p.parameter<<"\"";
        // A missing field has no submitted value, source line or numeric range.
        if (p.hint==review::Hint::decimal) {
            out<<",\"maxDecimalPlaces\":6,\"allowsNull\":"<<(p.parameter=="hpfHz"?"true":"false");
        } else if (p.hint!=review::Hint::missingToneParameter) {
            out<<(p.hint==review::Hint::eqNeedsFrequency?",\"frequencyRangeHz\":{":",\"range\":{")
               <<"\"min\":"<<p.low<<",\"max\":"<<p.high<<"}";
            if (p.parameter=="hpfHz") out<<",\"allowsNull\":true";
        }
    }
    out<<"},\"changes\":";
    writeChanges(out,before,preview?after:before);
    if (includeProcessing) {
        const char* effect=preview ? (settingsOnly?"settings_only":"effective_settings_changed")
                                   : unchanged?"unchanged":"not_evaluated";
        out<<",\"processing\":{\"comparison\":\""<<effect<<"\",\"audibilityTested\":false}";
    }
    out<<",\"nextStep\":{\"action\":\""
       <<(settingsOnly?"keep_as_draft_if_intended":preview?"review_original_in_workbench"
          :unchanged?"nothing_to_apply":"correct_input_and_preview_again")
       <<"\"";
    if (settingsOnly)
        out<<",\"message\":\"No effective processing setting changes against the selected baseline. "
             "Keep the original suggestion only if you intended to save these values for later. "
             "Review it against the actual Workbench draft before applying.\"";
    else if (preview)
        out<<",\"question\":\"After checking the original suggestion against your current offline draft, do you want to apply those changes?\"";
    out<<"}}\n";
    return out.str();
}
bool emit(std::string_view data) {
    return std::fwrite(data.data(),1,data.size(),stdout)==data.size() && std::fflush(stdout)==0;
}
int verifySavedTone(std::string_view bytes) {
    const auto checked=readBaseline(bytes);
    if (checked.error!=review::Error::ok) {
        if (checked.problem.hint==review::Hint::missingToneParameter) {
            const auto field=checked.problem.parameter; // Only a fixed allowlist name, not input.
            std::fprintf(stderr,"Saved tone refused: incomplete_saved_tone; missing %.*s. "
                                "Use the complete JSON from Save parameters.\n",
                         static_cast<int>(field.size()),field.data());
        } else {
            std::fprintf(stderr,"Saved tone refused: %s. Use one bare saved-tone v1 JSON object.\n",
                         category(checked.error));
        }
        return rejected;
    }
    // A verification report must never be usable as the tone or an approval.
    return emit("{\"schemaVersion\":1,\"kind\":\"offline-saved-tone-verification\","
                "\"format\":\"saved-tone-v1\",\"status\":\"valid\",\"parameterCount\":13,"
                "\"projectBound\":false,\"applied\":false,\"applicable\":false}\n") ? success : writeFailed;
}
} // namespace

int main(int argc,char** argv) try {
    if (argc==2 && std::string_view(argv[1])=="--help") { usage(stdout); return success; }
    const bool formatProvided=argc==6 && std::string_view(argv[4])==formatFlag;
    const bool includeProcessing=formatProvided && std::string_view(argv[5])==processingName;
    const bool explainMode=includeProcessing || (formatProvided && std::string_view(argv[5])==explainName);
    const auto has=[&](std::string_view operation,std::string_view mode) noexcept {
        return (argc==4 || explainMode) && std::string_view(argv[1])==operation &&
            std::string_view(argv[2])==baseFlag && std::string_view(argv[3])==mode;
    };
    const bool pair=has(pairFlag,snapshot);
    const bool verify=argc==2 && std::string_view(argv[1])==verifyFlag;
    if (!pair && !verify && !has(inputFlag,neutral)) {
        usage(stderr);  // No input inspection/read before the exact local-user operation.
        return usageError;
    }

    const auto byteLimit=pair ? limit*2 : limit;
    Stamp start{};
    if (!inspectStdin(start) || start.size==0 || start.size>byteLimit || !allowExactBytes()) {
        std::fputs(pair ? "Refused: stdin must be the complete, already-opened regular review pair (1-8192 bytes).\n"
                        : "Refused: stdin must be the complete, already-opened regular suggestion file (1-4096 bytes).\n",
                   stderr);
        return badInput;
    }
    std::array<char,limit*2+1> input{};
    // Read one extra byte to notice common concurrent changes. No path
    // reopen, other descriptor, text conversion, or reading after the limit.
    const auto n=std::fread(input.data(),1,static_cast<std::size_t>(start.size)+1,stdin);
    Stamp end{};
    if (std::ferror(stdin) || !std::feof(stdin) || n!=start.size || !inspectStdin(end) || start!=end) {
        std::fputs("Refused: input was unreadable or changed during review.\n",stderr);
        return badInput;
    }

    std::string_view proposal(input.data(),n);
    if (verify) return verifySavedTone(proposal);
    dsp::Params baseline{};
    const auto baselineName=pair ? snapshot : neutral;
    const auto reportRejection=[&](const Explanation& hints) {
        if (explainMode) return emit(explain(baseline,baseline,baselineName,hints,includeProcessing))?rejected:writeFailed;
        std::fprintf(stderr,"Review refused: %s.\n",hints.code);
        return rejected;
    };
    if (pair) {
        const auto split=baselineEnd(proposal);
        const auto saved=split ? readBaseline(proposal.substr(0,*split)) : SavedTone{};
        if (saved.error!=review::Error::ok) {
            // Only diagnose a delimited first document. Without its boundary
            // there is no trustworthy input slice for a field or line hint.
            if (includeProcessing && split) {
                const bool missing=saved.problem.hint==review::Hint::missingToneParameter;
                const auto hint=missing ? "include_missing_tone_parameter" :
                    saved.error==review::Error::syntax && saved.problem.hint==review::Hint::none
                        ? "use_one_bare_saved_tone_object" : hintFor(saved.error,saved.problem.hint);
                return reportRejection({ExplainOutcome::rejected,"invalid_saved_tone_baseline",hint,true,
                                        proposal.substr(0,*split),saved.problem,
                                        missing?"incomplete_saved_tone":category(saved.error)});
            }
            return reportRejection({ExplainOutcome::rejected,"invalid_saved_tone_baseline",
                                    "use_complete_13_parameter_snapshot",true});
        }
        baseline=saved.tone;
        proposal.remove_prefix(*split);
        // Account for the saved file's one optional record newline. Any
        // additional padding still counts against the existing proposal cap.
        if (proposal.starts_with("\r\n")) proposal.remove_prefix(2);
        else if (proposal.starts_with("\n")) proposal.remove_prefix(1);
        if (proposal.find_first_not_of(" \r\n\t")==std::string_view::npos)
            return reportRejection({ExplainOutcome::rejected,"missing_proposal","provide_one_v1_suggestion"});
    }
    // Detached tone values only. The snapshot is not proof of an App, its
    // current revision, or provenance. No Apply capability is created.
    review::Target isolated{baseline,review::Transport::stopped,review::Transport::stopped,1};
    review::Review reader(isolated);
    const auto staged=reader.stage(proposal);
    if (staged.error==review::Error::noChange) {
        return emit(explainMode ? explain(baseline,baseline,baselineName,
                         {ExplainOutcome::unchanged,"no_change","proposal_matches_selected_baseline"},includeProcessing)
                                : changes(baseline,baseline,baselineName))?success:writeFailed;
    }
    if (staged.error!=review::Error::ok || !staged.preview) {
        if (explainMode)
            return reportRejection({ExplainOutcome::rejected,category(staged.error),
                                    hintFor(staged.error,staged.problem.hint),false,proposal,staged.problem});
        std::fprintf(stderr,"Suggestion refused: %s.\n",category(staged.error));
        return rejected;
    }
    const auto& before=staged.preview->before;
    const auto& after=staged.preview->after;
    return emit(explainMode ? explain(before,after,baselineName,{ExplainOutcome::preview,"ok",nullptr},includeProcessing)
                            : changes(before,after,baselineName))?success:writeFailed;
} catch(...) {
    std::fputs("Review failed; nothing applied.\n",stderr);
    return writeFailed;
}
