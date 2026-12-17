#include "apps/desktop/mac_mp3_helper_preflight.hpp"
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace fs=std::filesystem;
namespace helper=voxgleam::desktop::mp3_helper;
using helper::Preflight;
void need(bool b) { if(!b) throw std::runtime_error("unexpected preflight result"); }
int main() try {
    auto p=(fs::canonical("/private/tmp")/"vg-helper-preflight.XXXXXX").string();
    need(::mkdtemp(p.data())!=nullptr);
    struct Cleanup {
        fs::path path;
        ~Cleanup() { std::error_code err; fs::remove_all(path,err); }
    } cleanup{p};
    const auto app=cleanup.path/"Proof.app", dir=app/"Contents"/"Helpers", leaf=dir/"mp3-decoder";
    fs::create_directories(dir);
    const auto id="app.voxgleam.proof.decoder", team="Z000000000";
    auto check=[&]{return helper::preflight(app,"mp3-decoder",id,team);};
    need(check()==Preflight::badPath);
    need(helper::preflight(app,"../escape",id,team)==Preflight::invalidExpectation);
    need(helper::preflight(app,"mp3-decoder","bad\"id",team)==Preflight::invalidExpectation);
    need(helper::preflight(app,"mp3-decoder",id,"")==Preflight::invalidExpectation);
    std::ofstream(leaf)<<"unsigned harmless synthetic bytes";
    need(check()==Preflight::invalidSignature);
    const auto alias=dir/"linked";
    fs::create_symlink(leaf,alias);
    need(helper::preflight(app,"linked",id,team)==Preflight::badPath);
    std::cout<<"PASS absent, unsigned, wrong policy syntax, path traversal and symlink refused\n";
    return 0;
} catch (const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
