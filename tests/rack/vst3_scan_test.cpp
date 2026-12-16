#include "core/rack/vst3_scan.hpp"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <thread>
#ifndef _WIN32
#include <sys/resource.h>
#endif

namespace {
namespace sc=voxgleam::rack::scan;
namespace fs=sc::fs;
using sc::Status;
using namespace std::chrono_literals;
void expect(bool pass,const char* why) { if (!pass) throw std::runtime_error(why); }
sc::Class record() {
    return {*sc::wire::uid("11223344000000008899AABBCCDDEEFF"),"\xE8\xAF\x95\xE5\x94\xB1 Vocal"};
}
int fixture(sc::Ticket id,const fs::path& path,const fs::path& reply) {
    const auto mode=path.stem().string();
    if (mode=="fail") return 17;
    if (mode=="crash") {
#ifndef _WIN32
        const rlimit core{0,0};
        ::setrlimit(RLIMIT_CORE,&core);
#endif
        std::abort();
    }
    if (mode=="bad" || mode=="huge") {
        std::ofstream f(reply,std::ios::binary);
        if (mode=="huge") f.seekp(sc::maxReply);
        f.put('X'); return 0;
    }
    if (mode=="stale") return sc::wire::write(reply,id+1,{})?0:1;
    if (mode=="empty") return sc::wire::write(reply,id,{})?0:1;
    if (mode=="hang") std::this_thread::sleep_for(15s);
#ifdef __linux__
    if (mode=="fork") {
        auto child=::fork();
        if (child<0) return 17;
        if (!child) {
            std::this_thread::sleep_for(600ms);
            std::ofstream marker(path.parent_path()/"descendant-survived");
            marker<<"unexpected";
            marker.close(); ::_exit(0);
        }
    }
#endif
    const auto one=record();
    const auto made=sc::wire::write(reply,id,{&one,1});
    if (mode=="early") std::this_thread::sleep_for(15s);
    return made?0:1;
}
struct Temp {
    fs::path dir=sc::detail::workspace(fs::canonical(fs::temp_directory_path()));
    Temp() { expect(!dir.empty(),"temporary private root"); }
    ~Temp() { std::error_code error; fs::remove_all(dir,error); }
    fs::path input(std::string_view name) const {
        auto n=dir/(std::string(name)+".vst3"); fs::create_directory(n); return n;
    }
};
sc::Completed wait(sc::Coordinator& coordinator,sc::Ticket id) {
    const auto end=std::chrono::steady_clock::now()+10s;
    do {
        if (auto result=coordinator.poll(id)) return std::move(*result);
        std::this_thread::sleep_for(4ms);
    } while (std::chrono::steady_clock::now()<end);
    throw std::runtime_error("never settled");
}
void protocol() {
    constexpr auto maxTicket=std::numeric_limits<sc::Ticket>::max();
    expect(sc::wire::ticket("18446744073709551615")==maxTicket &&
           sc::wire::ticket(L"18446744073709551615")==maxTicket &&
           sc::wire::ticket(L"73")==73, "valid ASCII integer range");
    expect(!sc::wire::ticket("18446744073709551616") &&
           !sc::wire::ticket(L"18446744073709551616") &&
           !sc::wire::ticket(L"") && !sc::wire::ticket(L"073") &&
           !sc::wire::ticket(L"+73") && !sc::wire::ticket(L" 73 ") &&
           !sc::wire::ticket(L"\u0131") && !sc::wire::ticket(L"1\u0132") &&
           !sc::wire::ticket(L"\uff11") &&
           !sc::wire::ticket(std::wstring_view{L"7\0",2}), "reject noncanonical or non-ASCII tickets");
    const auto one=record();
    auto bytes=sc::wire::encode(73,{&one,1});
    expect(bytes && sc::wire::decode(73,*bytes)==std::vector{one},"protocol roundtrip");
    expect(!sc::wire::decode(72,*bytes) &&
           !sc::wire::decode(73,std::string_view(*bytes).substr(0,bytes->size()-1)),"wrong ticket or truncation");
    expect(!sc::wire::uid("00000000000000000000000000000000") && !sc::wire::ticket("073"),"zero or noncanonical IDs");
    expect(!sc::wire::decode(73,*bytes+bytes->substr(bytes->find('\n')+1)),"duplicate IDs");
    expect(!sc::wire::decode(73,"VGSCAN1 73\n11223344000000008899AABBCCDDEEFF C080\n"),"invalid UTF8");
}
void subprocess(const fs::path& self) {
    Temp temp;
    sc::Coordinator c(self,temp.dir);
    auto run=[&](std::string_view mode,Status outcome,std::chrono::milliseconds limit=2s) {
        const auto started=c.start(temp.input(mode),limit);
        expect(started.status==Status::queued && started.ticket,"queue");
        auto result=wait(c,started.ticket);
        expect(result.status==outcome && result.ticket==started.ticket,"fixture outcome");
        expect(outcome==Status::listed ? result.classes==std::vector{record()} : result.classes.empty(),
               "unexpected listing");
        return started.ticket;
    };
    expect(c.start("relative.vst3").status==Status::invalidPath &&
           c.start(temp.dir).status==Status::invalidPath,"explicit package only");
#ifndef _WIN32
    auto alias=temp.dir/"alias.vst3";
    fs::create_directory_symlink(temp.input("actual"),alias);
    expect(c.start(alias).status==Status::invalidPath,"alias path");
#endif
    auto old=run("space (test) & quoting",Status::listed);
    run("empty",Status::empty);
    run("stale",Status::invalidReply);
    run("bad",Status::invalidReply);
    run("huge",Status::invalidReply);
    run("fail",Status::failed);
    run("crash",Status::failed);
    run("hang",Status::timeout,200ms);
    const auto early=c.start(temp.input("early"),2s);
    expect(early.status==Status::queued,"early-response fixture");
    // Wait for the reply to actually appear, so this is not a second mere
    // startup-timeout test. A successful file alone cannot publish results.
    const auto observe=std::chrono::steady_clock::now()+1400ms;
    bool exists=false;
    do {
        for (const auto& entry:fs::directory_iterator(temp.dir))
            if (entry.path().filename().string().starts_with("vgscan-") &&
                fs::exists(entry.path()/sc::resultName)) exists=true;
        if (!exists) std::this_thread::sleep_for(4ms);
    } while (!exists && std::chrono::steady_clock::now()<observe);
    expect(exists && !c.poll(early.ticket) && wait(c,early.ticket).status==Status::timeout,"reply before exit");
    const auto active=c.start(temp.input("cancel"));
    expect(active.status==Status::queued && active.ticket!=old && !c.cancel(old) && !c.poll(old),
           "stale generation affected current");
    expect(c.start(temp.input("busy")).status==Status::busy,"overlapping request");
    expect(c.cancel(active.ticket) && wait(c,active.ticket).status==Status::cancelled,"explicit cancellation");
#ifdef __linux__
    run("fork",Status::listed);
    std::this_thread::sleep_for(750ms);
    expect(!fs::exists(temp.dir/"descendant-survived"),"process group cleanup");
#endif
    run("fresh",Status::listed);
    for (const auto& e:fs::directory_iterator(temp.dir))
        expect(!e.path().filename().string().starts_with("vgscan-"),"response directory leaked");
}
void real(const fs::path& worker,const fs::path& ownedFixture) {
    Temp temp;
    sc::Coordinator c(worker,temp.dir);
    auto started=c.start(ownedFixture,8s);
    expect(started.status==Status::queued,"queue self-built factory fixture");
    auto actual=wait(c,started.ticket);
    if (actual.status!=Status::listed) std::fprintf(stderr,"factory helper status %d\n",int(actual.status));
    expect(actual.status==Status::listed && actual.classes==
        std::vector<sc::Class>{{*sc::wire::uid("ABCDEF019182FAEB56674C6D56673031"),"VoxGleam"}},
        "only VoxGleam effect class expected");
    std::puts("PASS actual isolated VST3 factory: self-built VoxGleam class UID, no controller or compatibility class");
}
}

#ifdef _WIN32
int wmain(int argc,wchar_t** argv) try {
    if (argc==5 && std::wstring_view(argv[1])==L"--scan") {
        auto id=sc::wire::ticket(std::wstring_view(argv[2]));
        return id?fixture(*id,argv[3],argv[4]):2;
    }
#else
int main(int argc,char** argv) try {
    if (argc==5 && std::string_view(argv[1])=="--scan") {
        auto id=sc::wire::ticket(argv[2]);
        return id?fixture(*id,argv[3],argv[4]):2;
    }
#endif
    protocol();
    subprocess(fs::canonical(argv[0]));
    std::puts("PASS isolated scan: scope, quoted argv, crash, timeout, cancel, stale/oversize/malformed reply and restart");
    if (argc==3) real(fs::canonical(argv[1]),fs::canonical(argv[2]));
    return 0;
} catch (const std::exception& e) { std::fprintf(stderr,"%s\n",e.what()); return 1; }
