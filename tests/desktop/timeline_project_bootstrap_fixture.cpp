// SPDX-License-Identifier: MIT
#include "apps/desktop/timeline_project_bootstrap.hpp"
#include "apps/desktop/timeline_project_executor.hpp"
#include <future>
#include <iostream>
#include <sys/wait.h>

namespace p=voxgleam::desktop::timeline_project_bootstrap;
namespace fs=std::filesystem;
namespace reg=p::nc::catalog;
using S=p::Status;
using A=p::Action;
int tests{};
void yes(bool ok,const char* label){if(!ok){std::cerr<<"FAIL "<<label<<'\n';std::exit(1);}++tests;}
p::r::Key key(unsigned n) {p::r::Key k{};k[0]=static_cast<std::uint8_t>(n);return k;}
std::string hex(const p::r::Key& k) {
    std::string out;const char d[]="0123456789abcdef";
    for(const auto x:k){out+=d[x>>4];out+=d[x&15];}return out;
}
int main(int argc,char** argv) {
    if(argc!=2 && argc!=4)return 2;
    const auto root=fs::canonical(argv[1]);
    p::fd::Fd dir(::open(root.c_str(),p::detail::dirFlags));
    if(!dir)return 2;
    const reg::g::Object group{key(1),key(2),key(3)},raw{key(1),key(4),key(5)},wet{key(1),key(6),key(7)};
    auto expectedRaw=reg::r::Digest{},expectedWet=reg::r::Digest{};expectedRaw[0]=8;expectedWet[0]=9;
    if(argc==4 && std::string_view(argv[2])=="--cold") {
        const auto reopen=p::runAct(dir.get(),A::openExisting);
        if(reopen.status!=S::ready || !reopen.project || hex(reopen.project->key)!=argv[3])return 4;
        const auto copy=reopen.project->catalog->find({reopen.project->key,key(44)});
        return copy?0:5;
    }
    yes(fs::is_empty(root),"fixture runs only against disposable directory");
    yes(p::runAct(-1,A::openExisting).status==S::unsafe,"no directory authority");
    yes(p::runAct(dir.get(),A::openExisting).status==S::missing && fs::is_empty(root),"open does not create");
    std::stop_source early;early.request_stop();
    yes(p::runAct(dir.get(),A::createNew,early.get_token()).status==S::cancelled && fs::is_empty(root),"cancelled creation does not write");
    yes(::fchmod(dir.get(),0755)==0,"fixture mode change");
    yes(p::runAct(dir.get(),A::createNew).status==S::unsafe && fs::is_empty(root),"non-private authority fails");
    yes(::fchmod(dir.get(),0700)==0,"fixture private mode");
    const auto created=p::runAct(dir.get(),A::createNew);
    yes(created.status==S::ready && created.project && p::r::detail::nonzero(created.project->key) &&
        created.project->catalog,"staged private workspace + durable key and catalog");
    yes(std::distance(fs::directory_iterator(root),fs::directory_iterator{})==1,"one published folder and no stage");
    const auto first=created.project->key;
    yes(p::runAct(dir.get(),A::createNew).status==S::exists,"no overwrite or replacement ID");
    auto reopened=p::runAct(dir.get(),A::openExisting);
    yes(reopened.status==S::ready && reopened.project && reopened.project->key==first,"same exact durable ID");
    reg::r::Fields sealed{first,key(44),1,48000,40,100,expectedRaw,expectedWet};
    auto saved=reg::registerNew({sealed,{group,raw,wet}},[&](auto a,const auto& b){return created.project->catalog->insertNew(a,b);});
    yes(saved==reg::Write::stored && reopened.project->catalog->find({first,key(44)}),"same independent catalog capability across opens");
    std::string runner=fs::canonical(argv[0]).string(),path=root.string(),firstHex=hex(first);
    const auto proc=::fork();
    if(proc==0){::execl(runner.c_str(),runner.c_str(),path.c_str(),"--cold",firstHex.c_str(),static_cast<char*>(nullptr));::_exit(127);}
    int state{};
    yes(proc>0 && ::waitpid(proc,&state,0)==proc && WIFEXITED(state) && WEXITSTATUS(state)==0,"fresh process resolves same key and catalog entry");

    const auto workspace=root/p::detail::groupLeaf, moved=root/"original-group";
    fs::rename(workspace,moved);
    fs::create_directory_symlink(moved,workspace);
    yes(p::runAct(dir.get(),A::openExisting).status==S::unsafe &&
        p::runAct(dir.get(),A::createNew).status==S::exists && fs::is_symlink(workspace),"links refused in open and do not get overwritten");
    fs::remove(workspace);fs::rename(moved,workspace);
    const auto cat=workspace/p::detail::catalogLeaf;
    const auto real=workspace/"cat-original";fs::rename(cat,real);fs::create_directory_symlink(real,cat);
    yes(p::runAct(dir.get(),A::openExisting).status==S::unsafe,"symlink catalog rejected");
    fs::remove(cat);fs::rename(real,cat);
    const auto kid=workspace/p::detail::keyLeaf;
    const p::fd::Fd damaged(::open(kid.c_str(),O_WRONLY|O_NOFOLLOW));
    const char flip=1;
    yes(damaged && ::pwrite(damaged.get(),&flip,1,p::detail::magic.size())==1,"fixture simple key tamper");
    yes(p::runAct(dir.get(),A::openExisting).status==S::unsafe,"checksum mismatch cannot mint a different project key");

    namespace ex=voxgleam::desktop::timeline_project_executor;
    ex::Serial::Queue later;
    {
        ex::Serial one;later=one.queue();
        std::promise<void> haveEntered,release,finished;
        auto entered=haveEntered.get_future(),allow=release.get_future(),final=finished.get_future();
        std::vector<unsigned> order;const auto main=std::this_thread::get_id();
        yes(later([&]{order.push_back(std::this_thread::get_id()!=main?11:99);haveEntered.set_value();allow.wait();}),"queue explicit command");
        yes(entered.wait_for(std::chrono::seconds(4))==std::future_status::ready,"background worker runs no inline code");
        for(unsigned i=0;i<7;++i)yes(later([&,i]{order.push_back(20+i);if(i==2)throw 1;}),"bounded serial enqueue");
        yes(later([&]{order.push_back(50);finished.set_value();}) && !later([]{}),"bounded admission");
        release.set_value();yes(final.wait_for(std::chrono::seconds(4))==std::future_status::ready,"worker survives job exception");
        yes(order==std::vector<unsigned>{11,20,21,22,23,24,25,26,50},"strict FIFO and caller thread independence");
        one.stop();yes(!later([]{}),"queue refuses after explicit stop");
    }
    yes(!later([]{}),"obsolete workspace queue cannot revive worker");
    std::cout<<"PASS "<<tests<<" bootstrap and serial worker assertions\n";
}
