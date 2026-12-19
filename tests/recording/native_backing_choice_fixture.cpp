#include "core/use_case/native_backing_choice.hpp"
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

namespace choice=voxgleam::app::native_backing_choice;
namespace wav=voxgleam::app::backing_wav;
namespace fs=std::filesystem;

#if (defined(__linux__) && defined(O_PATH)) || \
    (defined(__APPLE__) && defined(O_NOFOLLOW_ANY) && defined(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES) && \
     defined(IOPOL_MATERIALIZE_DATALESS_FILES_OFF) && defined(SF_DATALESS))

namespace {
unsigned checks{};
void check(bool ok,const char* text) {
    if(!ok) throw std::runtime_error(text);
    ++checks;
}
using choice::Status;
constexpr wav::Selection selected{41,8,wav::Role::backing,48000};
struct Scratch {
    fs::path folder;
    Scratch() {
        const auto root=fs::canonical(fs::temp_directory_path());
        std::random_device random;
        for(unsigned i=0;i<8;++i) {
            auto candidate=root/("vg-native-choice-"+std::to_string(random()));
            if(fs::create_directory(candidate)) {folder=std::move(candidate);return;}
        }
        throw std::runtime_error("fixture scratch unavailable");
    }
    ~Scratch() {if(!folder.empty()) {std::error_code e;fs::remove_all(folder,e);}}
};
void sample(const fs::path& destination,float level=.125f) {
    voxgleam::app::detail::write_wav(destination,48000,{level,-.25f,.5f});
}
std::vector<char> raw(const fs::path& path) {
    std::ifstream in(path,std::ios::binary);
    return {std::istreambuf_iterator<char>(in),{}};
}
void substitute(const fs::path& desired) {
    const auto twin=desired.parent_path()/"fixture-twin.wav";
    const auto held=desired.parent_path()/"fixture-old.wav";
    fs::copy_file(desired,twin);
    fs::last_write_time(twin,fs::last_write_time(desired));
    fs::rename(desired,held);
    fs::rename(twin,desired);
    check(raw(held)==raw(desired) && fs::last_write_time(held)==fs::last_write_time(desired),
          "synthetic replacement keeps same name, size, mtime and bytes but has different native identity");
}
void none(const choice::Result& answer,Status wanted,const char* why) {
    check(answer.status==wanted && !answer.file && !answer.identity,why);
}
}

int main() try {
    static_assert(choice::supported);
    Scratch s;
    check(fs::create_directory(s.folder/"choice folder"),"own nested folder fixture");
    const auto original=s.folder/"choice folder"/"voice backing.WAV";
    sample(original);
    const choice::PickerApproval approved{selected,original};
    const auto baseline=raw(original);

    check(!choice::Choice::accept(approved,false),"no explicit backing chooser gesture");
    auto wrong=approved;wrong.selection.role=wav::Role::alreadyMixed;
    check(!choice::Choice::accept(wrong,true),"non-backing role cannot become a source");
    wrong=approved;wrong.exactPath="relative.wav";
    check(!choice::Choice::accept(wrong,true),"never search current/recent/default relative paths");
    wrong.exactPath=s.folder/"choice folder"/".."/"something.wav";
    check(!choice::Choice::accept(wrong,true),"reject parent traversal, do not canonicalize it");
    wrong.exactPath=s.folder/"alias:data.wav";
    check(!choice::Choice::accept(wrong,true),"refuse non-plain path syntax");
    wrong.exactPath=s.folder/"sample.mp3";
    check(!choice::Choice::accept(wrong,true),"no codec or extension fallback");

    auto token=choice::Choice::accept(approved,true);
    check(bool(token),"trusted picker creates a one-shot grant");
    auto moved=std::move(*token);
    unsigned calls{};
    const auto current=[&]{++calls;return approved;};
    none(std::move(*token).open(current),Status::stale,"moved-from grant cannot open a second file");
    auto opened=std::move(moved).open(current);
    check(opened.status==Status::opened && opened.file && opened.identity && calls==3 && opened.file->unchanged(),
          "return exact native descriptor handoff, still current on every boundary");
    none(std::move(moved).open(current),Status::stale,"consumed grant cannot be used again");
    check(calls==3,"repeated consumption made no observer or I/O call");

    // Native original descriptors have left open() scope. Its exact SelectedFile
    // retains them independently and the existing importer decodes the WAV.
    const auto hydrated=opened.file->load(selected,[&]{return selected;});
    check(hydrated.snapshot && hydrated.snapshot->identity().volume==opened.identity->volume &&
          hydrated.snapshot->identity().inode==opened.identity->inode && hydrated.snapshot->frames()==3 &&
          hydrated.snapshot->at(0).audio.left.front()==.125f && raw(original)==baseline,
          "same chosen read-only object flows through existing WAV decoder untouched");

    token.reset();token.emplace(std::move(*choice::Choice::accept(approved,true)));
    auto another=approved;++another.selection.chooserRevision;
    none(std::move(*token).open([&]{return another;}),Status::stale,"stale chooser revoked before walking any path");
    token.reset();token.emplace(std::move(*choice::Choice::accept(approved,true)));
    another=approved;another.exactPath=s.folder/"different.wav";
    none(std::move(*token).open([&]{return another;}),Status::stale,"same generation cannot substitute another path");
    std::stop_source cancelled;
    auto cancelledPick=choice::Choice::accept(approved,true);
    cancelled.request_stop();
    none(std::move(*cancelledPick).open(current,cancelled.get_token()),Status::cancelled,"cancel before any path open");
    none(std::move(*cancelledPick).open(current),Status::stale,"cancellation still consumes this one shot");

    const auto leafLink=s.folder/"leaf-link.wav";
    fs::create_symlink(original,leafLink);
    const choice::PickerApproval leafApproval{selected,leafLink};
    auto link=choice::Choice::accept(leafApproval,true);
    none(std::move(*link).open([&]{return leafApproval;}),Status::unsafe,"do not follow selected leaf symlink");
    fs::create_directory_symlink(original.parent_path(),s.folder/"parent-link");
    const choice::PickerApproval parentApproval{selected,s.folder/"parent-link"/original.filename()};
    auto parentLink=choice::Choice::accept(parentApproval,true);
    none(std::move(*parentLink).open([&]{return parentApproval;}),Status::unsafe,"no followed path component");
    const auto namedPipe=s.folder/"not-a-regular.wav";
    check(::mkfifo(namedPipe.c_str(),0600)==0,"fixture creates a local named pipe without opening its data");
    const choice::PickerApproval special{selected,namedPipe};
    auto fifo=choice::Choice::accept(special,true);
    none(std::move(*fifo).open([&]{return special;}),Status::unsafe,"refuse a non-regular leaf before data open");

    // The opener certifies the chosen object, not an inferred format or role.
    // Existing importer later rejects a malformed RIFF; the opener never
    // reads enough bytes to pretend otherwise.
    const auto opaque=s.folder/"malformed.wav";
    {std::ofstream f(opaque,std::ios::binary);f<<"not a wav";}
    const choice::PickerApproval opaqueApproval{selected,opaque};
    auto opaquePick=choice::Choice::accept(opaqueApproval,true);
    const auto untouched=std::move(*opaquePick).open([&]{return opaqueApproval;});
    check(untouched.file && untouched.status==Status::opened &&
          untouched.file->load(selected,[&]{return selected;}).status==wav::Status::invalidWav,
          "native handoff does not parse/read audio; the existing parser detects invalid content");

    for(const unsigned boundary:{2u,3u}) {
        const auto dir=s.folder/std::to_string(boundary);
        check(fs::create_directory(dir),"fixture isolates replacement cases");
        const auto candidate=dir/"replace.wav";
        sample(candidate);
        const choice::PickerApproval approval{selected,candidate};
        auto during=choice::Choice::accept(approval,true);
        calls=0;
        none(std::move(*during).open([&]{
            if(++calls==boundary) substitute(candidate);
            return approval;
        }),Status::stale,"reject same-byte/mtime object replacement before or after the one data open");
        check(calls==boundary,"fixture reached the exact substitution boundary");
    }
    const auto direct=s.folder/"ancestor";
    const auto shifted=s.folder/"ancestor-moved";
    check(fs::create_directory(direct) && fs::create_directory(direct/"leaf"),"fixture nests path components");
    const auto leaf=direct/"leaf"/"backing.wav";
    sample(leaf);
    const choice::PickerApproval ancestor{selected,leaf};
    auto changingAncestor=choice::Choice::accept(ancestor,true);
    calls=0;
    none(std::move(*changingAncestor).open([&]{
        if(++calls==3) {
            fs::rename(direct,shifted);
            check(fs::create_directory(direct) && fs::create_directory(direct/"leaf"),
                  "fixture replaces ancestor after final data descriptor exists");
            fs::copy_file(shifted/"leaf"/"backing.wav",leaf);
        }
        return ancestor;
    }),Status::stale,"retaining final parent FD is not enough; check every exact ancestor");
    check(calls==3 && fs::exists(shifted/"leaf"/"backing.wav"),"old pinned directory retained its actual file");

    substitute(original);
    check(opened.file->load(selected,[&]{return selected;}).status==wav::Status::stale &&
          hydrated.snapshot->at(0).audio.left.front()==.125f,
          "replacement after handoff cannot change the immutable previous snapshot or be imported by old lease");
    std::cout<<checks<<" explicit native backing chooser handoff checks passed\n";
    return 0;
} catch(const std::exception& e) {
    std::cerr<<"FAIL "<<e.what()<<'\n';return 1;
}
#else
int main() {static_assert(!choice::supported); std::cout<<"native chooser handoff unsupported; no fallback\n";}
#endif
