// Optional local-only executable. No application/session, file picker, audio,
// external process or network integration. The only input is a user-preopened
// regular-file stdin; this program never accepts or resolves a path.
#include "core/recommend/suggestion.hpp"
#include <array>
#include <cstdint>
#include <cstdio>
#include <iomanip>
#include <locale>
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
constexpr std::string_view baseFlag="--baseline";
constexpr std::string_view neutral="neutral-v1";
enum Exit { success=0, usageError=2, badInput=3, rejected=4, writeFailed=5 };

void usage(std::FILE* file) {
    std::fputs("Usage: voxgleam-suggestion-review --review-saved-stdin --baseline neutral-v1"
               " < approved-local-suggestion.json\n"
               "Read-only parameter diff against fixed neutral-v1; no project or Apply authority.\n",file);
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

std::string changes(const dsp::Params& before,const dsp::Params& after) {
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
    out<<"]}\n";
    return out.str();
}
bool emit(const std::string& data) {
    return std::fwrite(data.data(),1,data.size(),stdout)==data.size() && std::fflush(stdout)==0;
}
} // namespace

int main(int argc,char** argv) try {
    if (argc==2 && std::string_view(argv[1])=="--help") { usage(stdout); return success; }
    if (argc!=4 || std::string_view(argv[1])!=inputFlag || std::string_view(argv[2])!=baseFlag ||
        std::string_view(argv[3])!=neutral) {
        usage(stderr);  // No input inspection/read before the exact local-user operation.
        return usageError;
    }

    Stamp start{};
    if (!inspectStdin(start) || start.size==0 || start.size>limit || !allowExactBytes()) {
        std::fputs("Refused: stdin must be the complete, already-opened regular suggestion file (1-4096 bytes).\n",stderr);
        return badInput;
    }
    std::array<char,limit+1> input{};
    // Read one extra byte to notice common concurrent changes. No path
    // reopen, other descriptor, text conversion, or reading after the limit.
    const auto n=std::fread(input.data(),1,static_cast<std::size_t>(start.size)+1,stdin);
    Stamp end{};
    if (std::ferror(stdin) || !std::feof(stdin) || n!=start.size || !inspectStdin(end) || start!=end) {
        std::fputs("Refused: input was unreadable or changed during review.\n",stderr);
        return badInput;
    }

    // Fixed synthetic/offline state. Not a check of any running app or
    // the user's transport status. This executable never invokes Apply.
    constexpr dsp::Params baseline{};
    review::Target isolated{baseline,review::Transport::stopped,review::Transport::stopped,1};
    review::Review reader(isolated);
    const auto staged=reader.stage(std::string_view(input.data(),n));
    if (staged.error==review::Error::noChange)
        return emit(changes(baseline,baseline))?success:writeFailed;
    if (staged.error!=review::Error::ok || !staged.preview) {
        std::fprintf(stderr,"Suggestion refused: %s.\n",category(staged.error));
        return rejected;
    }
    return emit(changes(staged.preview->before,staged.preview->after))?success:writeFailed;
} catch(...) {
    std::fputs("Review failed; nothing applied.\n",stderr);
    return writeFailed;
}
