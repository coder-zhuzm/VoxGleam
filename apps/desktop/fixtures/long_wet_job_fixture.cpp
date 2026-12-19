#include "apps/desktop/long_wet_export_job.hpp"
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <latch>
#include <thread>
using namespace desktop::long_wet_export;
namespace fs=std::filesystem;
enum class S {saved,stale,cancelled,invalidDestination,failed};
struct Dest {std::uint64_t revision;int directory;fs::path path;bool explicitlyChosen;};
struct Transport {
    const std::thread::id ui=std::this_thread::get_id();bool alive=true;
    bool current() const {if(ui!=std::this_thread::get_id())std::abort();return alive;}
};
struct Fake {
    mutable std::latch entered{1},proceed{1},beforeCommit{1},allowCommit{1};
    mutable unsigned calls{},publishes{};bool pauseAfterCheck=false;
    fs::path expected; std::uint64_t revision;
    explicit Fake(fs::path p,std::uint64_t r):expected(std::move(p)),revision(r) {}
    template<class Current,class Guard>
    S saveGuarded(const Dest& d,Current current,Guard guard,std::stop_token) const {
        if(d.revision!=revision || d.path!=expected || d.directory<0 || !d.explicitlyChosen)return S::failed;
        ++calls;entered.count_down();proceed.wait();
        if(!current())return S::stale;
        if(pauseAfterCheck){beforeCommit.count_down();allowCommit.wait();}
        auto commit=[&] {++publishes;return S::saved;};
        const auto first=guard(commit);
        if(first==S::saved && guard(commit)!=S::stale)return S::failed; // double publish cannot re-run commit
        return first;
    }
};
using J=Job<Fake,S,Dest,Transport>;
unsigned checks{};
void chk(bool good,const char* name){++checks;if(!good){std::cerr<<name<<'\n';std::exit(1);}}
int main(){
 char tmp[]="/tmp/voxgleam-ui-job-XXXXXX";auto p=::mkdtemp(tmp);chk(p!=nullptr,"temp");
 const fs::path parent=p, path=parent/"export.wav"; const Ticket take{7,8,9,10};
 auto make=[&](bool explicitClick,int revision,const J::Source& shown,const J::Source& now,const std::shared_ptr<Transport>& lease){
     auto f=Folder::pin(parent,123,true);chk(bool(f),"owned folder");
     return J::begin(shown,now,123,revision,std::move(*f),path,explicitClick,lease);
 };
 auto source=[&]{auto fake=std::make_shared<Fake>(path,123);return std::pair{fake,J::Source{take,fake}};};
 auto [a,s]=source();auto lease=std::make_shared<Transport>();
 chk(!make(false,123,s,s,lease),"no click");chk(!make(true,124,s,s,lease),"late chooser");
 auto t=s;t.take.savedVersion++;
 chk(!make(true,123,s,t,lease),"different saved ticket");
 t=s;t.archive=source().first;
 chk(!make(true,123,s,t,lease),"same visible ticket with other archive");
 auto zero=s;zero.take.owner=0;
 chk(!make(true,123,zero,zero,lease),"missing owner");
 lease->alive=false;chk(!make(true,123,s,s,lease),"no transport");lease->alive=true;
 for(int mode=0;mode<8;mode++){
    auto [f,sc]=source();auto j=make(true,123,sc,sc,lease);chk(bool(j),"start");
    f->entered.wait();chk(!j->done()&&!j->result(),"in flight, not a save");
    auto now=sc;
    if(mode==1)now.take.lease++;
    if(mode==2)now.archive=source().first;
    if(mode==5)lease->alive=false;
    j->observe(now,mode==3?124:123,mode!=4);
    lease->alive=true;
    if(mode==6)j->revoke();
    if(mode==7) { // move picked parent, replace with empty owned dir
        fs::rename(parent,parent.string()+".moved");fs::create_directory(parent);
        fs::permissions(parent,fs::perms::owner_all);
    }
    f->proceed.count_down();
    auto until=std::chrono::steady_clock::now()+std::chrono::seconds(3);
    while(!j->done() && std::chrono::steady_clock::now()<until)std::this_thread::yield();
    auto expect=mode==0?S::saved:mode==7?S::invalidDestination:S::stale;
    chk(j->result()==expect,"terminal result");chk(f->calls==1 && f->publishes==(mode==0),"one exact publish or none");
    j.reset();
    if(mode==7){fs::remove(parent);fs::rename(parent.string()+".moved",parent);}
 }
 { // Retirement wins AFTER the worker's last positive liveness observation.
    auto [f,sc]=source();f->pauseAfterCheck=true;
    auto j=make(true,123,sc,sc,lease);chk(bool(j),"precommit race");
    f->entered.wait();f->proceed.count_down();f->beforeCommit.wait();
    j->revoke();f->allowCommit.count_down();
    auto limit=std::chrono::steady_clock::now()+std::chrono::seconds(3);
    while(!j->done() && std::chrono::steady_clock::now()<limit)std::this_thread::yield();
    chk(j->result()==S::stale && f->publishes==0,"late revoke cannot slip past guard");
 }
 chk(fs::is_empty(parent),"fake never writes a WAV");fs::remove(parent);
 std::cout<<checks<<" desktop job lifecycle checks passed\n";
}
