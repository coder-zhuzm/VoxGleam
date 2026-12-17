#include "apps/desktop/mac_mp3_owned_child.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mach-o/dyld.h>
#include <spawn.h>
#include <thread>
using namespace std::chrono_literals;
namespace own=voxgleam::desktop::mac_mp3_child;
using own::policy::Child;
extern char** environ;
void need(bool ok){if(!ok) std::abort();}
int main(int argc,char** argv){
    if(argc==2 && !std::strcmp(argv[1],"--clean"))return 0;
    if(argc==2 && !std::strcmp(argv[1],"--reject"))return 4;
    if(argc==2 && !std::strcmp(argv[1],"--wait")){
        std::this_thread::sleep_for(10s); return 0;
    }
    need(argc==1 && own::defaultWaitPolicy());
    char image[4096]{}; std::uint32_t n=sizeof(image);
    need(_NSGetExecutablePath(image,&n)==0 && image[0]=='/');
    auto spawn=[&](char* mode){
        pid_t p{}; char* args[]{image,mode,nullptr};
        need(::posix_spawn(&p,image,nullptr,nullptr,args,environ)==0 && p>0);
        return p;
    };
    auto wait=[](own::OwnedChild& child, Child s){
        const auto until=std::chrono::steady_clock::now()+3s;
        while(s==Child::running && std::chrono::steady_clock::now()<until){
            std::this_thread::sleep_for(2ms); s=child.observe();
        }
        return s;
    };
    char clean[]="--clean", reject[]="--reject", sleeping[]="--wait";
    own::OwnedChild good(spawn(clean));
    need(wait(good,good.observe())==Child::successReaped && good.requestStop()==Child::noOwnership);
    own::OwnedChild bad(spawn(reject));
    need(wait(bad,bad.observe())==Child::failureReaped);
    own::OwnedChild live(spawn(sleeping));
    need(wait(live,live.requestStop())==Child::failureReaped && live.requestStop()==Child::noOwnership);
    std::puts("PASS native child: clean/rejected exit and owned cancellation, once-only reaping");
}
