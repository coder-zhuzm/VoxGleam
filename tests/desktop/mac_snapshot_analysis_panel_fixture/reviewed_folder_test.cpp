#include "apps/desktop/reviewed_capture_folder.hpp"
#include <cstdlib>
#include <iostream>

using desktop::mac_capture_app::ReviewedCaptureFolder;
namespace fs=std::filesystem;
void ck(bool b) { if(!b) std::exit(EXIT_FAILURE); }
int main(int argc,char** argv) {
    ck(argc==2);
    const auto root=fs::canonical(argv[1]);
    ck(fs::is_empty(root) && ::chmod(root.c_str(),0700)==0);
    const auto live=root/"actual";
    fs::create_directory(live); ck(::chmod(live.c_str(),0700)==0);
    ck(!ReviewedCaptureFolder::pin(live,0,true));
    ck(!ReviewedCaptureFolder::pin(live,2,false));
    const auto linked=root/"link";
    fs::create_directory_symlink(live,linked);
    ck(!ReviewedCaptureFolder::pin(linked,2,true));
    fs::create_directory(live/"child"); ck(::chmod((live/"child").c_str(),0700)==0);
    ck(!ReviewedCaptureFolder::pin(linked/"child",2,true));
    auto pin=ReviewedCaptureFolder::pin(live,2,true);
    ck(pin.has_value() && pin->borrow(live,2).has_value());
    ck(!pin->borrow(live,3) && !pin->borrow(live/"child",2));
    ck(::chmod(live.c_str(),0755)==0 && !pin->borrow(live,2));
    ck(::chmod(live.c_str(),0700)==0 && pin->borrow(live,2).has_value());
    fs::rename(live, root/"moved");
    fs::create_directory(live); ck(::chmod(live.c_str(),0700)==0);
    ck(!pin->borrow(live,2));
    std::cout<<"PASS: exact chooser revision, private directory, symlink and replacement fences\n";
}
