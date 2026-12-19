// POSIX-only black-box regression. No user recordings, device access or path discovery.
// Build with C++20 -I. -Icore/dsp/include; run without arguments.
#include "core/timeline/project_storage.hpp"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sys/wait.h>

namespace fs = std::filesystem;
namespace t = voxgleam::timeline;
namespace d = t::document;
namespace s = t::project_storage;
namespace {
using Fd = voxgleam::recording::native_capture_destination::detail::Fd;
void expect(bool ok, const char* reason) {
    if (!ok) throw std::runtime_error(reason);
}
d::Key key(unsigned char n) { d::Key k{}; k.fill(n); return k; }
auto sources(bool fresh) {
    d::Binding a{}, b{};
    a.key=key(2); a.publishedVersion=1;
    a.rawPcm.fill(20); a.wetPcm.fill(30);
    a.current={fresh ? 84u:1u, fresh ? 700u:10u, 44100,t::maxFrame-128,128};
    // Two distinct published takes with identical geometry and audio identity;
    // ephemeral ids/order are reversed on the next launch.
    b=a; b.key=key(3); b.current.take=fresh ? 83u:2u;
    return fresh ? std::vector<d::Binding>{b,a} : std::vector<d::Binding>{a,b};
}
void child(bool fresh, const fs::path& path) {
    const auto cat=sources(fresh);
    const std::array stamps{cat[0].current,cat[1].current};
    const s::Scope scope{key(1),fresh?51u:50u,fresh?0u:1u,fresh?81u:80u,fresh?91u:90u};
    s::Observed snapshot{scope,cat};
    Fd dir(::open(path.c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW));
    expect(bool(dir),"private directory");
    const std::string name="session.vgedits";
    const auto obs=[&]{return snapshot;};
    if (!fresh) {
        const std::array clips{t::Clip{10,stamps[0],{126,128},t::maxFrame-5},
                               t::Clip{20,stamps[1],{125,128},t::maxFrame-3}};
        auto e=t::Editor::create(44100,clips,stamps);
        auto grant=s::Choice::accept({s::Request::saveNew,scope,dir.get(),-1,name,true});
        expect(e && grant && std::move(*grant).saveNew(*e,obs).status==s::Status::saved,"fresh save");
        return;
    }
    Fd selected(::openat(dir.get(),name.c_str(),O_RDONLY|O_NOFOLLOW|O_CLOEXEC));
    auto open=[&](auto observer) {
        auto grant=s::Choice::accept({s::Request::openChosen,scope,dir.get(),selected.get(),name,true});
        expect(bool(grant),"explicit readonly selection");
        return std::move(*grant).openChosen(observer);
    };
    auto good=open(obs);
    expect(good.status==s::Status::opened && good.editor && good.editor->clips().size()==2,"cold open");
    const auto& e=*good.editor;
    const auto base=t::maxFrame-5;
    const std::array<t::Frame,5> rel{126,127,125,126,127};
    for (size_t i=0;i<5;++i) {
        auto point=e.locate(base+i,stamps);
        expect(point && point->clip==(i<2?10u:20u) && point->source==stamps[i<2?1:0] &&
               point->relativeFrame==rel[i] && point->absoluteFrame==t::maxFrame-128+rel[i],
               "seam, exact per-take binding and high frame arithmetic");
    }
    expect(!e.locate(base-1,stamps) && !e.locate(t::maxFrame,stamps),"half-open endpoints");
    // Matching content on a different take must not repair an absent binding.
    auto missing=snapshot; missing.sources[0].key=key(4);
    auto wrong=open([&]{return missing;});
    expect(!wrong.editor && wrong.status==s::Status::invalidDocument &&
           wrong.document==d::Error::missingSource,"same audio different source");
    unsigned calls=0;
    auto replaced=open([&]{
        auto view=snapshot;
        if (++calls==2) ++view.sources[1].current.revision;
        return view;
    });
    expect(!replaced.editor && replaced.status==s::Status::stale && calls==2,
           "discard fully parsed editor when source replaced before adoption");
    // Functional wire-format cases, structurally complete, including checksum.
    const auto original=d::save(key(1),e,e.revision(),cat);
    expect(original.error==d::Error::none,"cold canonical export");
    for (unsigned which=0;which<3;++which) {
        auto bytes=original.bytes;
        const size_t second=36+136;
        const size_t offset=second+(which==0 ? 128 : (which==1 ? 112 : 120));
        const t::Frame value=which==0?t::maxFrame-2:(which==1?128:129);
        for(unsigned i=0;i<8;++i) bytes.at(offset+i)=static_cast<unsigned char>(value>>(8*i));
        const auto payload=std::span(bytes).first(bytes.size()-64);
        const auto sum=d::wire::checksum(payload);
        std::copy(sum.begin(),sum.end(),bytes.end()-64);
        const auto bad=d::load(key(1),bytes,cat);
        expect(!bad.editor && bad.error==d::Error::invalidLayout,"invalid boundary rejected: overflow, empty or past end");
    }
    auto again=open(obs);
    expect(again.editor && again.status==s::Status::opened &&
           std::ranges::equal(again.editor->clips(),e.clips()) &&
           std::distance(fs::directory_iterator(path),fs::directory_iterator{})==1,
           "rejected operations leave source project usable and no auxiliary files");
}
}
int main(int argc,char** argv) try {
    if(argc==3 && (std::string_view(argv[1])=="save" || std::string_view(argv[1])=="open")) {
        child(std::string_view(argv[1])=="open",argv[2]); return 0;
    }
    if(argc!=1) return 2;
    char target[]="/tmp/voxgleam-cold-qa-XXXXXX";
    expect(::mkdtemp(target)!=nullptr,"mkdtemp");
    struct Cleanup {const char* dir; ~Cleanup(){std::error_code ec; fs::remove_all(dir,ec);}} cleanup{target};
    for (auto mode:{"save","open"}) {
        pid_t pid=::fork(); expect(pid>=0,"fork");
        if(!pid){::execlp(argv[0],argv[0],mode,target,(char*)nullptr); ::_exit(126);}
        int status{}; pid_t ret;
        do {ret=::waitpid(pid,&status,0);} while(ret<0 && errno==EINTR);
        expect(ret==pid && WIFEXITED(status) && WEXITSTATUS(status)==0,"worker process must pass");
    }
    std::cout<<"PASS: cold save/reopen across two independent processes, twin sources, 64-bit seams and stale adoption\n";
} catch(const std::exception& e){std::cerr<<"FAIL: "<<e.what()<<'\n';return 1;}
