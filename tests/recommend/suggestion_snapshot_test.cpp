#include "core/use_case/suggestion_snapshot.hpp"
#include "core/use_case/suggestion_file.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <random>
#include <stdexcept>
#include <utility>
#include <string>

namespace sv=voxgleam::app::suggestion_snapshot;
namespace incoming=voxgleam::app::suggestion_file;
namespace dsp=voxgleam::dsp;
namespace review=voxgleam::recommend::suggestion;
namespace fs=std::filesystem;

namespace {
int failures{};
void expect(bool ok,const char* label) { if (!ok) { ++failures; std::cerr<<label<<'\n'; } }
void put(const fs::path& path,std::string_view input) {
    std::ofstream file(path,std::ios::binary); file<<input;
}
std::string get(const fs::path& path) {
    std::ifstream file(path,std::ios::binary);
    return {std::istreambuf_iterator<char>(file),std::istreambuf_iterator<char>()};
}

class Scratch final {
public:
    Scratch() {
        const auto base=fs::temp_directory_path();
        std::random_device random;
        for (int attempt=0;attempt<8;++attempt) {
            auto candidate=base/("voxgleam-d7-snapshot-"+std::to_string(random())+
                                 "-"+std::to_string(random()));
            if (fs::create_directory(candidate)) { owned_=std::move(candidate); return; }
        }
        throw std::runtime_error("unable to reserve isolated test directory");
    }
    Scratch(const Scratch&)=delete;
    Scratch& operator=(const Scratch&)=delete;
    ~Scratch() {
        std::error_code ignored;
        if (!owned_.empty()) fs::remove_all(owned_,ignored); // Only this test's exclusive directory.
    }
    [[nodiscard]] const fs::path& path() const noexcept { return owned_; }
private:
    fs::path owned_;
};
}

int main(int argc,char** argv) try {
    const bool emitFixture=argc==2 && std::string_view(argv[1])=="--emit-fixture-json";
    if (argc!=1 && !emitFixture) return 2;
    const Scratch scratch;
    const auto root=fs::canonical(scratch.path()); // macOS /var or /tmp can itself be an alias.
    const auto source=root/"synthetic-original.wav";
    const auto oldLevel=root/"existing-A-B.json";
    constexpr auto bytes="unchanged fixture WAV";
    put(source,bytes);
    put(oldLevel,"existing comparison fixture");
    constexpr auto stopped=review::Transport::stopped;
    constexpr auto yes=review::Consent::confirmedLocally;
    review::Target target{{},stopped,stopped,5};
    target.params.outputDb=-3; // Must not travel in a D7 suggestion.
    review::Review editor(target);
    const auto unseen=editor.stage(R"({"schemaVersion":1,"params":{"hpfHz":75}})").preview;
    expect(!sv::AcceptedDraft::capture(target,unseen),"validation alone cannot save");
    expect(editor.apply(unseen,review::Consent::confirmedLocally)==review::Error::ok,"fixture prior accepted action");
    const auto saved=sv::AcceptedDraft::capture(target,unseen);
    if (!saved) return 1;
    expect(saved->current(target,unseen),"bound to the accepted current ticket");
    expect(saved->json().find("outputDb")==std::string_view::npos &&
           saved->json().find("synthetic")==std::string_view::npos &&
           saved->json().find("path")==std::string_view::npos,"no output gain, identifiers, path or source data");
    const auto exportedContext=saved->forAgentContext(target,unseen,yes);
    expect(exportedContext && exportedContext->size()<4096 &&
           exportedContext->starts_with(R"({"schemaVersion":1,"kind":"offline-draft-context","applicable":false)") &&
           exportedContext->find(saved->json())!=std::string::npos &&
           exportedContext->find("outputDb")==std::string::npos &&
           exportedContext->find("revision")==std::string::npos &&
           exportedContext->find("synthetic")==std::string::npos,
           "agent context only wraps the approved allowlisted values; no identifiers or output gain");
    auto trialTarget=target;
    review::Review trialInbox(trialTarget);
    expect(exportedContext && trialInbox.stage(*exportedContext).error==review::Error::forbidden &&
           trialTarget.params==target.params && trialTarget.revision==target.revision,
           "agent context must be explicitly different from an applicable suggestion");
    expect(!saved->forAgentContext(target,unseen,review::Consent::none) &&
           !saved->forAgentContext(target,{},yes),"no consent or applied ticket cannot copy");
    ++trialTarget.revision;
    expect(!saved->forAgentContext(trialTarget,unseen,yes),"stale revision cannot copy");
    trialTarget=target;
    trialTarget.params.hpfHz=84;
    expect(!saved->forAgentContext(trialTarget,unseen,yes),"changed draft cannot copy");
    trialTarget=target;
    trialTarget.streaming=review::Transport::active;
    expect(!saved->forAgentContext(trialTarget,unseen,yes),"active streaming cannot copy");
    trialTarget=target;
    trialTarget.recording=review::Transport::unknown;
    expect(!saved->forAgentContext(trialTarget,unseen,yes),"unknown recording state cannot copy");
    const auto out=root/fs::path(u8"独立建议.json");
    const auto allowed=[] {return true;};
    expect(sv::saveNew({},*saved,allowed)==sv::Result::cancelled,"explicit no-save");
    expect(sv::saveNew(root/"must-not-write.wav",*saved,allowed)==sv::Result::invalidName,"only JSON");
    expect(sv::saveNew(root/"no:ads.json",*saved,allowed)==sv::Result::invalidName,"no colon/ADS alias");
    expect(sv::saveNew(out,*saved,[]{return false;})==sv::Result::stale && !fs::exists(out),
           "stale on arrival refuses to write");
    int checks=0;
    expect(sv::saveNew(out,*saved,[&] {return ++checks==1;})==sv::Result::stale && !fs::exists(out),
           "revoked during staging refuses publication");
    expect(sv::saveNew(out,*saved,allowed)==sv::Result::saved && get(out)==saved->json(),"portable saved bytes");
    const auto oldParams=target.params;
    const auto oldRev=target.revision;
    expect(sv::saveNew(out,*saved,allowed)==sv::Result::alreadyExists &&
           get(out)==saved->json() && target.params==oldParams && target.revision==oldRev,
           "repeated save neither overwrites nor changes target");
    expect(sv::saveNew(oldLevel,*saved,allowed)==sv::Result::alreadyExists &&
           get(oldLevel)=="existing comparison fixture","existing A/B JSON untouched");

    checks=0;
    const auto collision=root/"collision.json";
    expect(sv::saveNew(collision,*saved,[&] {
        if (++checks==2) put(collision,"racing existing file");
        return true;
    })==sv::Result::alreadyExists && get(collision)=="racing existing file",
           "last-moment same name never replaced");

#ifndef _WIN32
    const auto link=root/"linked.json";
    fs::create_symlink(source,link);
    expect(sv::saveNew(link,*saved,allowed)==sv::Result::alreadyExists && fs::is_symlink(link) &&
           get(source)==bytes,"WAV symlink not followed or altered");
    const auto dangling=root/"dangling.json";
    fs::create_symlink(root/"missing.json",dangling);
    expect(sv::saveNew(dangling,*saved,allowed)==sv::Result::alreadyExists && fs::is_symlink(dangling),
           "dangling symlink still occupies destination");
#endif
    for (const auto& entry:fs::directory_iterator(root))
        expect(!entry.path().filename().u8string().starts_with(u8".voxgleam-pending-"),"no staging debris");

    review::Target fresh{{},stopped,stopped,1};
    review::Review second(fresh);
    const auto opened=incoming::readChosen(out,fresh,allowed);
    expect(opened.status==incoming::Status::loaded && opened.text==saved->json() &&
           fresh.revision==1 && fresh.params==dsp::Params{},"explicit open sees exact portable bytes without mutation");
    const auto replay=second.stage(opened.text);
    auto expected=target.params; expected.outputDb=0;
    expect(replay.error==review::Error::ok && replay.preview && replay.preview->after==expected &&
           fresh.params==dsp::Params{},"saved JSON can be reviewed again without automatic change");

    using S=incoming::Status;
    expect(incoming::readChosen({},fresh,allowed).status==S::cancelled &&
           fresh.params==dsp::Params{} && fresh.revision==1,"cancel does not modify target");
    expect(incoming::readChosen(out,fresh,[]{return false;}).status==S::stale,"closed owner before read");
    checks=0;
    const auto revoked=incoming::readChosen(out,fresh,[&]{return ++checks==1;});
    expect(revoked.status==S::stale && revoked.text.empty(),"closed owner after read returns no content");
    fresh.recording=review::Transport::unknown;
    expect(incoming::readChosen(out,fresh,allowed).status==S::stale,"unknown transport refuses open");
    fresh.recording=stopped;
    expect(incoming::readChosen(source,fresh,allowed).status==S::unsafe,"non-JSON name refused");
    expect(incoming::readChosen(fs::path("relative.json"),fresh,allowed).status==S::unsafe,"relative path refused");

    const auto invalid=root/"invalid-case.json";
    for (const auto& [body,error]:{
             std::pair{R"({"schemaVersion":2,"params":{"hpfHz":75}})",review::Error::unsupportedVersion},
             std::pair{R"({"schemaVersion":1,"params":{"hpfHz":75,"hpfHz":80}})",review::Error::duplicate},
             std::pair{R"({"schemaVersion":1,"params":{"hpfHz":222}})",review::Error::outOfRange},
             std::pair{R"({"schemaVersion":1,"params":{"outputDb":5}})",review::Error::forbidden},
             std::pair{R"({"schemaVersion":1,"params":{"hpfHz":75},"apply":true})",review::Error::forbidden},
             std::pair{R"({"schemaVersion":1,"params":)",review::Error::syntax},
         }) {
        put(invalid,body);
        const auto refused=incoming::readChosen(invalid,fresh,allowed);
        expect(refused.status==S::rejected && refused.validation==error && refused.text.empty(),
               "reject old, duplicate, out-of-range, forbidden or malformed proposal, keep content private");
    }
    put(invalid,"{\r\n \"schemaVersion\":1,\r\n \"params\":{\r\n  \"eq[0].db\":-4.5\r\n }}");
    auto addressed=incoming::readChosen(invalid,fresh,allowed);
    expect(addressed.status==S::rejected && addressed.validation==review::Error::outOfRange &&
           addressed.text.empty() && addressed.problem.line==4 && addressed.problem.parameter=="eq[0].db" &&
           addressed.problem.low==-3 && addressed.problem.high==3,"rejected file safely exposes range and CRLF line");
    put(invalid,"{\r\"schemaVersion\":1,\r\"params\":{\r\"private-name\":3}}");
    addressed=incoming::readChosen(invalid,fresh,allowed);
    expect(addressed.status==S::rejected && addressed.validation==review::Error::forbidden &&
           addressed.problem.line==4 && addressed.problem.parameter.empty() && addressed.text.empty(),
           "bare CR line is reported without leaking keys");
    put(invalid,"{\n\"schemaVersion\":1,\n\"params\":{\"hpfHz\":65,\n\"hpfHz\":80}}");
    addressed=incoming::readChosen(invalid,fresh,allowed);
    expect(addressed.status==S::rejected && addressed.validation==review::Error::duplicate &&
           addressed.problem.line==4 && addressed.problem.parameter.empty() && addressed.text.empty(),
           "locate duplicate file key on its second line without exposing key");
    put(invalid,"{\n \"schemaVersion\":1,\n \"params\":");
    addressed=incoming::readChosen(invalid,fresh,allowed);
    expect(addressed.status==S::rejected && addressed.validation==review::Error::syntax &&
           !addressed.problem.line && addressed.problem.parameter.empty() && addressed.text.empty(),
           "do not invent locations for generic syntax errors");
    put(invalid,"not a valid suggestion");
    expect(incoming::readChosen(invalid,fresh,allowed).status==S::rejected,"not a bare JSON document");
    std::string nul(saved->json());
    nul.push_back('\0');
    put(invalid,nul);
    expect(incoming::readChosen(invalid,fresh,allowed).status==S::rejected,"NUL payload refused intact");
    std::string boundary(saved->json());
    boundary.resize(incoming::maxBytes,' ');
    put(invalid,boundary);
    expect(incoming::readChosen(invalid,fresh,allowed).status==S::loaded,"exactly 4096 is permitted");
    boundary.push_back(' ');
    put(invalid,boundary);
    const auto oversized=incoming::readChosen(invalid,fresh,allowed);
    expect(oversized.status==S::tooLarge && oversized.text.empty(),"no truncation of overlong body");
    const auto folder=root/"directory.json";
    fs::create_directory(folder);
    expect(incoming::readChosen(folder,fresh,allowed).status==S::unsafe,"directory renamed JSON cannot load");
#ifndef _WIN32
    expect(incoming::readChosen(link,fresh,allowed).status==S::unsafe &&
           incoming::readChosen(dangling,fresh,allowed).status==S::unsafe,"both existing and dangling symlinks refused");
    const auto alias=root/"linked-parent";
    fs::create_directory_symlink(root,alias);
    expect(incoming::readChosen(alias/out.filename(),fresh,allowed).status==S::unsafe,
           "parent symlink not traversed");
    const auto collisionLink=root/"hard-linked.json";
    fs::create_hard_link(out,collisionLink);
    expect(incoming::readChosen(collisionLink,fresh,allowed).status==S::unsafe &&
           incoming::readChosen(out,fresh,allowed).status==S::unsafe,"hard links refuse all names of shared object");
    fs::remove(collisionLink); // Own synthetic artifact only.
#endif
    expect(fresh.params==dsp::Params{} && fresh.revision==1 && get(out)==saved->json() &&
           get(source)==bytes && get(oldLevel)=="existing comparison fixture",
           "all file opens are read only, including the valid re-review");
    target.streaming=review::Transport::active;
    expect(!saved->current(target,unseen) && !sv::AcceptedDraft::capture(target,unseen),
           "transport change revokes eligibility");
    target.streaming=stopped;
    expect(editor.undo(unseen,review::Consent::confirmedLocally)==review::Error::ok &&
           !saved->current(target,unseen) && get(out)==saved->json() && get(source)==bytes,
           "undo invalidates pending save but keeps prior explicit output and source");

    review::Target precise{{},stopped,stopped,1};
    precise.params.eq[0].q=1.0000001;
    review::Review next(precise);
    const auto accepted=next.stage(R"({"schemaVersion":1,"params":{"hpfHz":75}})").preview;
    expect(next.apply(accepted,review::Consent::confirmedLocally)==review::Error::ok &&
           !sv::AcceptedDraft::capture(precise,accepted),"reject values that would silently round");
    // Hand only this fixture's synthetic on-disk export to the standalone
    // verifier. No caller path, real project or application is used.
    if (emitFixture && !failures) {
        std::cout<<get(out);
        std::cout.flush();
        if (!std::cout) return 2;
    }
    return failures ? 1 : 0;
} catch (...) {
    std::cerr<<"isolated suggestion snapshot fixture failed\n";
    return 2;
}
