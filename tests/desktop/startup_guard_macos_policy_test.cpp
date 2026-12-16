// No files, real app, task-port queries, framework calls or IPC.
#include "apps/desktop/startup_guard_macos_policy.hpp"
#include <iostream>
#include <limits>
#include <string_view>

namespace p=voxgleam::desktop::singleton::mac_policy;
using voxgleam::desktop::singleton::Scope;

int main() {
    constexpr auto prod=Scope::production;
    constexpr auto lab=Scope::audioLab;
    constexpr auto unknown=static_cast<Scope>(99);
    constexpr p::Identity own{100,1,501,501,501,2000};
    constexpr p::Identity owner{101,2,501,501,501,2000};
    constexpr p::Bundle local{"app.voxgleam.desktop","/Example/VoxGleam.app",
                             "/Example/VoxGleam.app/Contents/MacOS/VoxGleam"};
    constexpr p::Bundle otherId{"elsewhere.app","/Example/VoxGleam.app",
                               "/Example/VoxGleam.app/Contents/MacOS/VoxGleam"};
    constexpr p::Bundle otherBundle{"app.voxgleam.desktop","/Other/VoxGleam.app",
                                   "/Example/VoxGleam.app/Contents/MacOS/VoxGleam"};
    constexpr p::Bundle wrongExec{"app.voxgleam.desktop","/Example/VoxGleam.app",
                                 "/Example/VoxGleam.app/Contents/MacOS/Other"};
    constexpr p::Bundle noExec{"app.voxgleam.desktop","/Example/VoxGleam.app",""};
    unsigned checked{};
    bool ok=true;
    const auto proves=[&](bool got,bool want,const char* label) {
        ++checked;
        if (got!=want) { std::cerr<<"FAIL: "<<label<<'\n'; ok=false; }
    };
    const auto attempt=[&](p::Identity before,p::Identity after,p::Bundle bundle) {
        return p::sameLaunchTarget(prod,owner.pid,own,before,after,local,bundle);
    };
    proves(p::validLogin(own,501),true,"normal login");
    proves(p::validLogin(own,502),false,"account owner mismatch");
    proves(p::validLogin({100,1,0,0,0,2000},0),false,"privileged account not a GUI owner");
    proves(p::validLogin({100,1,501,501,501,0},501),false,"no GUI audit session");
    proves(p::validLogin({100,1,501,501,501,std::numeric_limits<std::uint32_t>::max()},501),false,"unassigned session");
    proves(p::lockName(prod)!=p::lockName(lab) && !p::lockName(lab).empty(),true,"no production/Lab lock collision");
    proves(p::lockName(unknown).empty(),true,"unknown scope never yields a lock name");
    proves(attempt(owner,owner,local),true,"same verified kernel holder/app");
    proves(p::sameLaunchTarget(lab,owner.pid,own,owner,owner,local,local),false,"wrong scope");
    proves(p::sameLaunchTarget(unknown,owner.pid,own,owner,owner,local,local),false,"unknown scope");
    proves(p::sameLaunchTarget(prod,-1,own,owner,owner,local,local),false,"no kernel holder");
    proves(p::sameLaunchTarget(prod,own.pid,own,own,own,local,local),false,"never activate self");
    proves(p::sameLaunchTarget(prod,102,own,owner,owner,local,local),false,"process is not the kernel holder");
    proves(attempt(owner,{101,3,501,501,501,2000},local),false,"PID reused or exec changed");
    proves(attempt({101,2,501,501,501,2001},{101,2,501,501,501,2001},local),false,"different login ASID");
    proves(attempt({101,2,502,501,501,2000},{101,2,502,501,501,2000},local),false,"different real UID");
    proves(attempt({101,2,501,502,501,2000},{101,2,501,502,501,2000},local),false,"different effective UID");
    proves(attempt({101,2,501,501,502,2000},{101,2,501,501,502,2000},local),false,"different authenticated login UID");
    proves(attempt(owner,owner,otherId),false,"off-brand bundle identifier");
    proves(attempt(owner,owner,otherBundle),false,"same name at different canonical bundle location");
    proves(attempt(owner,owner,wrongExec),false,"mismatched canonical executable");
    proves(attempt(owner,owner,noExec),false,"missing executable evidence");
    proves(p::sameLaunchTarget(prod,owner.pid,own,owner,owner,noExec,noExec),false,"two unknown paths aren't evidence");
    if (ok) std::cout<<"PASS: "<<checked<<" deterministic macOS launch identity policy checks\n";
    return ok?0:1;
}
