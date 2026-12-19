#include "core/timeline/project_storage.hpp"
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sys/resource.h>

namespace t=voxgleam::timeline;
namespace d=t::document;
namespace s=t::project_storage;
namespace fd=voxgleam::recording::native_capture_destination::detail;
namespace fs=std::filesystem;
using Status=s::Status;

// Optional Linux kernel-error injection: compile with
// -DVG_TEST_WRAP_DIRSYNC -Wl,--wrap=fsync. Normal builds call libc directly.
#if defined(__linux__) && defined(VG_TEST_WRAP_DIRSYNC)
namespace injection {
    inline int mode{}, calls{}, first{}, second{};
    inline ino_t parentIno{};
}
extern "C" int __real_fsync(int);
extern "C" int __wrap_fsync(int fd) {
    using namespace injection;
    struct stat st{};
    if(mode && ::fstat(fd,&st)==0 && S_ISDIR(st.st_mode)) {
        ++calls;
        const bool parent=st.st_ino==parentIno;
        if(parent) ++second; else ++first;
        if((mode==1 && !parent) || (mode==2 && parent)) {errno=EIO;return -1;}
        if(mode==3 && ((parent && second==1) || (!parent && first==1))) {errno=EINTR;return -1;}
    }
    return __real_fsync(fd);
}
#endif
namespace {
int checks{};
void check(bool yes,const char* reason) {
    if(!yes) {std::cerr<<"FAIL "<<reason<<'\n';std::exit(1);}++checks;
}
template<std::size_t N> std::array<std::uint8_t,N> pattern(unsigned seed) {
    std::array<std::uint8_t,N> result{};for(std::size_t i=0;i<N;++i) result[i]=static_cast<std::uint8_t>(seed+3*i);
    return result;
}
void writeOwned(int parent,const char* leaf,std::string_view bytes) {
    fd::Fd f(::openat(parent,leaf,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600));
    check(f&&::write(f.get(),bytes.data(),bytes.size())==static_cast<ssize_t>(bytes.size())&&f.close(),"test-owned file");
}
std::string readOwned(const fs::path& p) {
    std::ifstream f(p,std::ios::binary);
    return {std::istreambuf_iterator<char>(f),std::istreambuf_iterator<char>()};
}
bool noStages(const fs::path& dir) {
    for(const auto& e:fs::directory_iterator(dir)) if(e.path().filename().native().starts_with(".vg-linked-pending-")) return false;
    return true;
}
}

int main(int argc,char** argv) {
    if(argc!=2 || !fs::is_empty(argv[1])) {std::cerr<<"need empty private test directory\n";return 2;}
    const fs::path path=argv[1];
    fd::Fd parent(::open(argv[1],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC));
    check(bool(parent),"open explicitly selected directory");
    const d::Key project=pattern<16>(1);
    d::Binding a{pattern<16>(2),71,pattern<32>(3),pattern<32>(4),{9,401,48000,22,35}};
    d::Binding b{pattern<16>(3),81,pattern<32>(5),pattern<32>(6),{10,501,48000,77,20}};
    const std::array catalog{a.current,b.current};
    const std::array initial{t::Clip{40,a.current,{5,21},2},t::Clip{42,b.current,{3,9},28}};
    auto ed=t::Editor::create(48000,initial,catalog);
    check(ed&&ed->split(1,40,7,catalog)==t::Status::ok&&ed->trim(2,43,{9,16},catalog)==t::Status::ok,"real editor initial cuts");
    const s::Scope saveScope{project,901,ed->revision(),601,1501};
    const s::Scope openScope{project,902,0,602,1502}; // separate editor lifetime and chooser generation
    const s::Observed saveCurrent{saveScope,{a,b}};
    auto newer=saveCurrent.sources;
    newer[0].current.take=88;newer[0].current.revision=2401;
    newer[1].current.take=93;newer[1].current.revision=2501;
    const s::Observed openCurrent{openScope,newer};
    const auto currentSave=[&]{return saveCurrent;};
    const auto currentOpen=[&]{return openCurrent;};
    auto saveChoice=[&](const char* leaf,s::Scope scope){
        return s::Choice::accept({s::Request::saveNew,scope,parent.get(),-1,leaf,true});
    };
    auto openChoice=[&](const char* leaf,s::Scope scope,int exact){
        return s::Choice::accept({s::Request::openChosen,scope,parent.get(),exact,leaf,true});
    };
    check(!s::Choice::accept({s::Request::saveNew,saveScope,parent.get(),-1,"trial.vgedits",false}),"explicit action required");
    check(!saveChoice("../escape.vgedits",saveScope)&&!saveChoice("readme.md",saveScope)&&
          !saveChoice(".hidden.vgedits",saveScope)&&!saveChoice("dot:metadata.vgedits",saveScope),"leaf-only format");
    auto wrongScope=saveScope;wrongScope.chooserGeneration=0;
    check(!saveChoice("skip.vgedits",wrongScope),"nonzero fresh domain generation");
    writeOwned(parent.get(),"raw.wav","SYNTHETIC-ORIGINAL-RAW");
    writeOwned(parent.get(),"wet.wav","SYNTHETIC-ORIGINAL-WET");
    auto choice=saveChoice("take.vgedits",saveScope);
    int saveObservations=0;
    auto saved=std::move(*choice).saveNew(*ed,[&]{++saveObservations;return saveCurrent;});
    check(saved.status==Status::saved && !saved.editor && saveObservations==2,"actual staged no-clobber save, exactly two observations");
    check(std::move(*choice).saveNew(*ed,currentSave).status==Status::stale,"choice one-use");
    const auto exactBytes=readOwned(path/"take.vgedits");
    check(exactBytes.size()==36+3*136+64&&noStages(path),"exact file envelope and no temporary left behind");
    check(std::move(*saveChoice("take.vgedits",saveScope)).saveNew(*ed,currentSave).status==Status::exists&&
          readOwned(path/"take.vgedits")==exactBytes,"previous artifact not replaced");

#if defined(__linux__) && defined(VG_TEST_WRAP_DIRSYNC)
    struct stat parentStat{};
    check(::fstat(parent.get(),&parentStat)==0,"test directory identity");
    injection::parentIno=parentStat.st_ino;
    for(int scenario=1;scenario<=3;++scenario) {
        const auto target="dirsync-"+std::to_string(scenario)+".vgedits";
        injection::mode=scenario;injection::calls=injection::first=injection::second=0;
        auto receipt=std::move(*saveChoice(target.c_str(),saveScope)).saveNew(*ed,currentSave);
        injection::mode=0;
        check(receipt.status==(scenario==3?Status::saved:Status::publishedSyncUnconfirmed),
              "post-rename sync errors distinct from unpublished failure; EINTR retried");
        const int expected=scenario==3?2:1;
        check(injection::calls==2*expected && injection::first==expected && injection::second==expected,
              "both source and destination directory are synced independently");
        check(readOwned(path/target)==exactBytes&&noStages(path),"visible file preserved on uncertain sync");
        check(std::move(*saveChoice(target.c_str(),saveScope)).saveNew(*ed,currentSave).status==Status::exists,
              "ambiguous publication cannot overwrite on retry");
        fd::Fd f(::openat(parent.get(),target.c_str(),O_RDONLY|O_NOFOLLOW|O_CLOEXEC));
        check(f && std::move(*openChoice(target.c_str(),openScope,f.get())).openChosen(currentOpen).status==Status::opened,
              "explicit read-only reopen after publication");
    }
#endif

    fd::Fd first(::openat(parent.get(),"take.vgedits",O_RDONLY|O_NOFOLLOW|O_CLOEXEC));
    check(bool(first),"read-only user-approved descriptor");
    check(::lseek(first.get(),7,SEEK_SET)==7,"set preexisting offset");
    int openObservations=0;
    auto opener=openChoice("take.vgedits",openScope,first.get());
    auto reopened=std::move(*opener).openChosen([&]{++openObservations;return openCurrent;});
    check(reopened.status==Status::opened&&reopened.editor&&openObservations==2,"actual exact selected file reopen");
    check(::lseek(first.get(),0,SEEK_CUR)==7,"pinned input offset unchanged");
    const std::array newStamps{newer[0].current,newer[1].current};
    check(reopened.editor->clips().size()==3&&reopened.editor->revision()==1&&reopened.editor->undoDepth()==0&&
          reopened.editor->locate(2,newStamps)->relativeFrame==5&&
          !reopened.editor->locate(7,newStamps)&&!reopened.editor->locate(8,newStamps)&&
          reopened.editor->locate(9,newStamps)->relativeFrame==12&&
          reopened.editor->locate(28,newStamps)->source==newer[1].current,"exact cuts/gaps and newly authenticated runtime binding");
    check(std::move(*opener).openChosen(currentOpen).status==Status::stale,"open grant not reused");
    check(!openChoice("different.vgedits",openScope,first.get()),"does not try any unchosen name");
    fd::Fd writable(::openat(parent.get(),"take.vgedits",O_RDWR|O_NOFOLLOW|O_CLOEXEC));
    check(!openChoice("take.vgedits",openScope,writable.get()),"reject non-readonly handoff");

    int seen=0;
    auto collision=std::move(*saveChoice("collision.vgedits",saveScope)).saveNew(*ed,[&]{
        if(++seen==2) writeOwned(parent.get(),"collision.vgedits","UNRELATED");
        return saveCurrent;
    });
    check(collision.status==Status::exists&&readOwned(path/"collision.vgedits")=="UNRELATED"&&noStages(path),
          "late conflict cannot overwrite or leave staged data");

    for(unsigned kind=0;kind<6;++kind) {
        unsigned observes=0;const std::string target="refused-"+std::to_string(kind)+".vgedits";
        auto refused=std::move(*saveChoice(target.c_str(),saveScope)).saveNew(*ed,[&]{
            auto actual=saveCurrent;
            if(++observes==(kind==0?1u:2u)) {
                if(kind==0 || kind==1) ++actual.scope.chooserGeneration;
                if(kind==2) ++actual.scope.editorInstance;
                if(kind==3) ++actual.scope.mediaGeneration;
                if(kind==4) actual.sources[0].wetPcm[0]^=1;
                if(kind==5) actual.sources[1].current.revision++;
            }
            return actual;
        });
        check(refused.status==Status::stale&&!fs::exists(path/target)&&noStages(path),"revoked chooser/view/media cannot publish");
    }
    auto retire=t::Editor::create(48000,initial,catalog);
    s::Scope retireScope=saveScope;retireScope.editorRevision=retire->revision();++retireScope.editorInstance;
    unsigned steps=0;
    const auto retired=std::move(*saveChoice("retire.vgedits",retireScope)).saveNew(*retire,[&]{
        auto actual=saveCurrent;actual.scope=retireScope;
        if(++steps==2) {retire.reset();++actual.scope.editorInstance;}
        return actual;
    });
    check(retired.status==Status::stale&&!retire&&!fs::exists(path/"retire.vgedits")&&noStages(path),
          "editor retirement callback does not retain or access old UI storage");
    std::stop_source stop;
    unsigned observed=0;
    auto cancelled=std::move(*saveChoice("cancel.vgedits",saveScope)).saveNew(*ed,[&]{
        if(++observed==2) stop.request_stop();
        return saveCurrent;
    },stop.get_token());
    check(cancelled.status==Status::cancelled&&!fs::exists(path/"cancel.vgedits")&&noStages(path),"late cancel leaves nothing");

    const auto ignored=std::signal(SIGXFSZ,SIG_IGN);
    struct rlimit old{},low{};
    check(ignored!=SIG_ERR&&::getrlimit(RLIMIT_FSIZE,&old)==0,"short write test precondition");
    low=old;low.rlim_cur=17;
    check(::setrlimit(RLIMIT_FSIZE,&low)==0,"force actual positive bytes then kernel write failure");
    const auto badWrite=std::move(*saveChoice("short.vgedits",saveScope)).saveNew(*ed,currentSave);
    const auto restored=::setrlimit(RLIMIT_FSIZE,&old);
    (void)std::signal(SIGXFSZ,ignored);
    check(restored==0&&badWrite.status==Status::io&&!fs::exists(path/"short.vgedits")&&noStages(path),
          "kernel short-write failure cleans up without a final name");
    {
        auto refuse=s::Choice::accept({s::Request::saveNew,saveScope,parent.get(),-1,"broad.vgedits",true});
        unsigned count=0;
        const auto r=std::move(*refuse).saveNew(*ed,[&]{
            if(++count==2) check(::fchmod(parent.get(),0755)==0,"test broaden permissions");
            return saveCurrent;
        });
        check(::fchmod(parent.get(),0700)==0&&r.status==Status::unsafe&&!fs::exists(path/"broad.vgedits")&&noStages(path),
              "recheck current directory permissions at commit");
    }
    auto openMissing=std::move(*openChoice("take.vgedits",openScope,first.get())).openChosen([&]{
        auto actual=openCurrent;actual.sources.pop_back();return actual;
    });
    check(openMissing.status==Status::invalidDocument&&openMissing.document==d::Error::missingSource&&!openMissing.editor,
          "unlink/reconstruction needs new validated evidence, no filename fallback");
    observed=0;
    auto revokeOpen=std::move(*openChoice("take.vgedits",openScope,first.get())).openChosen([&]{
        auto actual=openCurrent;if(++observed==2) ++actual.scope.mediaGeneration;return actual;
    });
    check(revokeOpen.status==Status::stale&&!revokeOpen.editor,"revocation prevents adoption of parsed bytes");
    writeOwned(parent.get(),"oversize.vgedits",std::string(d::wire::maxBytes+1,'x'));
    fd::Fd oversize(::openat(parent.get(),"oversize.vgedits",O_RDONLY|O_NOFOLLOW|O_CLOEXEC));
    auto huge=std::move(*openChoice("oversize.vgedits",openScope,oversize.get())).openChosen(currentOpen);
    check(huge.status==Status::invalidDocument&&huge.document==d::Error::limit&&!huge.editor,
          "oversized regular file refused before any payload allocation");
    writeOwned(parent.get(),"mut.vgedits",exactBytes);
    fd::Fd changing(::openat(parent.get(),"mut.vgedits",O_RDONLY|O_NOFOLLOW|O_CLOEXEC));
    auto movedInput=openChoice("mut.vgedits",openScope,changing.get());
    observed=0;
    const auto substituted=std::move(*movedInput).openChosen([&]{
        if(++observed==2) {
            check(::renameat(parent.get(),"mut.vgedits",parent.get(),"old.vgedits")==0,"test move chosen input");
            writeOwned(parent.get(),"mut.vgedits",exactBytes);
        }
        return openCurrent;
    });
    check(substituted.status==Status::unsafe&&!substituted.editor,"byte-identical selected input replacement rejected");
    check(::symlinkat("take.vgedits",parent.get(),"linked.vgedits")==0&&
          !openChoice("linked.vgedits",openScope,first.get()),"symlink leaf cannot impersonate exact file");
    check(std::move(*saveChoice("linked.vgedits",saveScope)).saveNew(*ed,currentSave).status==Status::exists,
          "existing symlink cannot be clobbered by save");
    check(::linkat(parent.get(),"take.vgedits",parent.get(),"hard.vgedits",0)==0&&
          !openChoice("take.vgedits",openScope,first.get()),"hardlinks to project metadata rejected");
    check(readOwned(path/"raw.wav")=="SYNTHETIC-ORIGINAL-RAW"&&readOwned(path/"wet.wav")=="SYNTHETIC-ORIGINAL-WET"&&
          readOwned(path/"take.vgedits")==exactBytes&&noStages(path),"all real original bytes and initial project intact");
    std::cout<<"project storage: "<<checks<<" checks passed\n";
}
