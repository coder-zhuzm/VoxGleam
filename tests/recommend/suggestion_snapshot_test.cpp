#include "core/use_case/suggestion_snapshot.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <random>
#include <stdexcept>
#include <utility>
#include <string>

namespace sv=voxgleam::app::suggestion_snapshot;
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

int main() try {
    const Scratch scratch;
    const auto& root=scratch.path();
    const auto source=root/"synthetic-original.wav";
    const auto oldLevel=root/"existing-A-B.json";
    constexpr auto bytes="unchanged fixture WAV";
    put(source,bytes);
    put(oldLevel,"existing comparison fixture");
    constexpr auto stopped=review::Transport::stopped;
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
    const auto replay=second.stage(get(out));
    auto expected=target.params; expected.outputDb=0;
    expect(replay.error==review::Error::ok && replay.preview && replay.preview->after==expected &&
           fresh.params==dsp::Params{},"saved JSON can be reviewed again without automatic change");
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
    return failures ? 1 : 0;
} catch (...) {
    std::cerr<<"isolated suggestion snapshot fixture failed\n";
    return 2;
}
