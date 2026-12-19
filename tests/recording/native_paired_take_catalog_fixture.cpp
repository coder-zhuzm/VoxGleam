// SPDX-License-Identifier: MIT
#include "core/recording/native_paired_take_catalog.hpp"
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <sys/resource.h>
#include <sys/wait.h>

namespace n=voxgleam::recording::native_paired_take_catalog;
namespace c=n::catalog;
namespace fd=n::fd;
namespace fs=std::filesystem;
using W=c::Write;
#if defined(__linux__) && defined(VG_TEST_WRAP_DIRSYNC)
static int syncMode{},fileSyncs{},dirSyncs{};
extern "C" int __real_fsync(int);
extern "C" int __wrap_fsync(int d) {
    struct stat s{};
    if(syncMode && ::fstat(d,&s)==0) {
        const bool dir=S_ISDIR(s.st_mode);
        auto& count=dir?dirSyncs:fileSyncs;
        ++count;
        if(syncMode==(dir?2:1)) {errno=EIO;return -1;}
        if(syncMode==3 && count==1) {errno=EINTR;return -1;}
    }
    return __real_fsync(d);
}
#endif
namespace {
int checks{};
void check(bool ok,const char* why) {
    if(!ok) {std::cerr<<"FAIL "<<why<<'\n';std::exit(1);}
    ++checks;
}
template<std::size_t N> std::array<std::uint8_t,N> bytes(unsigned x) {
    std::array<std::uint8_t,N> out{};
    for(auto& b:out) b=static_cast<std::uint8_t>(x++);
    return out;
}
const auto project=bytes<16>(20);
const c::g::Objects objects{
  {bytes<16>(71),bytes<16>(22),bytes<16>(157)},
  {bytes<16>(71),bytes<16>(39),bytes<16>(158)},
  {bytes<16>(71),bytes<16>(56),bytes<16>(159)}};
c::WriterSeal proof(unsigned id) {
    return {{project,bytes<16>(id),1,48000,12,48000*181,bytes<32>(100),bytes<32>(32)},objects};
}
c::Address address(unsigned id) {return {project,bytes<16>(id)};}
fd::Fd privateDir(int parent,const char* leaf) {
    fd::Fd d(::openat(parent,leaf,O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW));
    struct stat s{};
    check(d && fd::privateDirectory(d.get(),s),"private test folder");
    return d;
}
bool hasLeaf(int parent,const char* leaf) {
    struct stat s{};
    return ::fstatat(parent,leaf,&s,AT_SYMLINK_NOFOLLOW)==0;
}
bool noPending(const fs::path& root) {
    for(const auto& leaf:fs::directory_iterator(root))
        if(leaf.path().filename().native().starts_with(".vg-catalog-pending-")) return false;
    return true;
}
void putTestNode(int dir,const char* name,std::span<const std::uint8_t> bytes) {
    fd::Fd f(::openat(dir,name,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600));
    check(f && ::write(f.get(),bytes.data(),bytes.size())==static_cast<ssize_t>(bytes.size()) &&
          f.close(),"create controlled test-only node");
}
void inject(int dir,const c::Encoded& original,const n::Store& store,const auto& insert) {
#if defined(__linux__) && defined(VG_TEST_WRAP_DIRSYNC)
    for(int mode=1;mode<=3;++mode) {
        const auto id=static_cast<unsigned>(40+mode);
        syncMode=mode;fileSyncs=dirSyncs=0;
        const auto outcome=c::registerNew(proof(id),insert);
        const auto name=n::detail::named(address(id));
        const auto find=store.find(address(id));
        if(mode==1) {
            check(outcome==W::failed && !hasLeaf(dir,name->data()) && !find &&
                  fileSyncs==1 && !dirSyncs,"file sync error leaves no visible leaf");
        } else if(mode==2) {
            check(outcome==W::syncUnconfirmed && hasLeaf(dir,name->data()) && !find &&
                  fileSyncs==1 && dirSyncs==2,"directory sync error preserves final leaf but denies lookup");
        } else {
            check(outcome==W::stored && find && fileSyncs==2 && dirSyncs==3,"retry interrupted file and dir sync");
        }
        syncMode=0;
        if(mode==2) check(store.find(address(id)).has_value() &&
                          c::registerNew(proof(id),insert)==W::collision,
                          "fresh successful exact lookup secures directory; no clobber retry");
    }
#else
    (void)dir;(void)store;(void)insert;
#endif
    (void)original;
}
void concurrent(const n::Store& store,const auto& insert) {
    int start[2];check(::pipe(start)==0,"start barrier");
    std::array<pid_t,2> children{};
    for(auto& child:children) {
        child=::fork();check(child>=0,"fork fixture claimer");
        if(!child) {
            (void)::close(start[1]);
            char ok{};
            if(::read(start[0],&ok,1)!=1) ::_exit(5);
            const auto result=c::registerNew(proof(73),insert);
            ::_exit(result==W::stored?2:result==W::collision?3:4);
        }
    }
    (void)::close(start[0]);
    check(::write(start[1],"XX",2)==2,"race two processes");
    (void)::close(start[1]);
    unsigned wins=0,collisions=0;
    for(const auto child:children) {
        int status{};
        check(::waitpid(child,&status,0)==child && WIFEXITED(status),"fixture exit");
        wins+=WEXITSTATUS(status)==2;collisions+=WEXITSTATUS(status)==3;
    }
    check(wins==1 && collisions==1 && store.find(address(73)).has_value(),"one exclusive winner, one collision");
}

void publish(int root, const fs::path& path) {
    check(::mkdirat(root,"registry",0700)==0,"create provisioned test registry");
    auto d=privateDir(root,"registry");
    const auto store=n::Store::pinAppPrivateDirectory(d.get());
    check(bool(store) && !n::Store::pinAppPrivateDirectory(-1),"only valid directory descriptor");
#if defined(__linux__)
    const fd::Fd pathOnly(::openat(root,"registry",O_PATH|O_DIRECTORY|O_CLOEXEC));
    check(pathOnly && !n::Store::pinAppPrivateDirectory(pathOnly.get()),"reject metadata-only descriptor");
#endif
    const auto insert=[&](c::Address a,const c::Encoded& b){return store->insertNew(a,b);};
    const auto name=n::detail::named(address(1));
    check(name && c::registerNew(proof(1),insert)==W::stored && hasLeaf(d.get(),name->data()),"real exclusive durable file");
    check(c::registerNew(proof(1),insert)==W::collision,"never replaces an existing row");
    const auto original=store->find(address(1));check(bool(original),"exact authorized row");
    check(store->insertNew(address(2),*original)==W::invalid && !store->find(address(2)) &&
          !store->find({project,{}}),"wrong key and nil key fail closed");

    const auto probe=n::detail::named(address(2));
    check(::symlinkat(name->data(),d.get(),probe->data())==0 && !store->find(address(2)) &&
          c::registerNew(proof(2),insert)==W::collision && ::unlinkat(d.get(),probe->data(),0)==0,
          "symlink rejected, never removed or followed by store");
    check(::linkat(d.get(),name->data(),d.get(),probe->data(),0)==0 && !store->find(address(1)) &&
          !store->find(address(2)) && ::unlinkat(d.get(),probe->data(),0)==0,"hardlink aliases rejected");
    check(::mkfifoat(d.get(),probe->data(),0600)==0 && !store->find(address(2)) &&
          c::registerNew(proof(2),insert)==W::collision && ::unlinkat(d.get(),probe->data(),0)==0,
          "FIFO not read/blocked");
    std::array<std::uint8_t,c::rowBytes+1> oversize{};
    putTestNode(d.get(),probe->data(),oversize);
    check(!store->find(address(2)) && ::unlinkat(d.get(),probe->data(),0)==0,"oversized row refused");
    putTestNode(d.get(),probe->data(),std::span(*original).first(c::rowBytes-1));
    check(!store->find(address(2)) && ::unlinkat(d.get(),probe->data(),0)==0,"truncated row refused");
    auto malformed=*original;malformed.back()^=1;
    putTestNode(d.get(),probe->data(),malformed);
    check(!store->find(address(2)) && ::unlinkat(d.get(),probe->data(),0)==0,"bad checksum refused");
    putTestNode(d.get(),probe->data(),*original);
    check(!store->find(address(2)) && ::unlinkat(d.get(),probe->data(),0)==0,"row under another address refused");
    check(::fchmod(d.get(),0755)==0 && !n::Store::pinAppPrivateDirectory(d.get()) &&
          !store->find(address(1)) && c::registerNew(proof(2),insert)==W::failed &&
          ::fchmod(d.get(),0700)==0,"recheck private mode every operation");

    const auto shortName=n::detail::named(address(3));
    struct rlimit old{},limit{};
    const auto signalBefore=std::signal(SIGXFSZ,SIG_IGN);
    check(signalBefore!=SIG_ERR && ::getrlimit(RLIMIT_FSIZE,&old)==0,"kernel short write precondition");
    limit=old;limit.rlim_cur=19;
    check(::setrlimit(RLIMIT_FSIZE,&limit)==0,"real positive partial write then failure");
    const auto shortResult=c::registerNew(proof(3),insert);
    check(::setrlimit(RLIMIT_FSIZE,&old)==0,"restore test size limit");
    (void)std::signal(SIGXFSZ,signalBefore);
    check(shortResult==W::failed && !hasLeaf(d.get(),shortName->data()) && noPending(path/"registry"),
          "partial kernel write never publishes, no stage left");
    inject(d.get(),*original,*store,insert);
    concurrent(*store,insert);

    // Held store remains the exact original object, not the current spelling.
    check(::renameat(root,"registry",root,"moved")==0 && ::mkdirat(root,"registry",0700)==0,
          "test path replaced by fresh private directory");
    const auto other=privateDir(root,"registry");
    check(!hasLeaf(other.get(),name->data()) && store->find(address(1))==original &&
          c::registerNew(proof(4),insert)==W::stored &&
          !hasLeaf(other.get(),n::detail::named(address(4))->data()),
          "old pinned directory kept; no fallback to reused display path");
    check(noPending(path/"moved"),"no rejected owned temporary leaves");
    std::cout<<"catalog writer "<<checks<<" checks passed\n";
}
void reopen(int root) {
    const auto d=privateDir(root,"moved");
    const auto store=n::Store::pinAppPrivateDirectory(d.get());
    check(bool(store),"fresh process pinned trust root");
    auto lookup=[&](c::Address k){return store->find(k);};
    c::g::Scope scope{project,11,12,13};
    const c::g::Selection exact{scope,objects,14,true,true,true};
    for(unsigned id:{1,4,73}) {
        auto loaded=c::findAfterChoice(scope,address(id).take,exact,15,lookup);
        check(loaded && loaded->sealed==proof(id).sealed,"real catalog row reopens in separate process");
    }
    check(!store->find(address(3)),"failed transaction never discovered");
    std::cout<<"catalog restart "<<checks<<" checks passed\n";
}
}
int main(int argc,char** argv) {
    if(argc!=3) return 2;
    const auto root=privateDir(AT_FDCWD,argv[2]);
    if(std::string_view(argv[1])=="publish") {
        if(!fs::is_empty(argv[2])) return 2;
        publish(root.get(),argv[2]);
    } else if(std::string_view(argv[1])=="reopen") reopen(root.get());
    else return 2;
}
