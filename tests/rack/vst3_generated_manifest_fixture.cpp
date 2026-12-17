// Read generator stdout through the product C++ parser. Never open a package or worker.
#include "core/rack/vst3_install_manifest.hpp"
#include <cstdio>
#include <iostream>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

namespace mi=voxgleam::rack::scan::install;
namespace id=voxgleam::rack::scan::identity;

int main(int argc,char* argv[]) {
    if (argc!=6) return 2;
#ifdef _WIN32
    if (::_setmode(::_fileno(stdin),_O_BINARY)<0) return 2;
#endif
    const std::string_view target(argv[1]);
    if (target!="windows-x64" && target!="macos27-arm64") return 2;
    const auto windows=target=="windows-x64";
    const auto version=mi::detail::version(argv[2]);
    const auto source=mi::detail::digest<20>(argv[3]);
    const auto build=mi::detail::digest<32>(argv[4]);
    const auto manifestSha=mi::detail::digest<32>(argv[5]);
    if (!version || !source || !build || !manifestSha) return 2;

    const mi::Anchor anchor{windows?id::Layout::windowsX64Own:id::Layout::macArm64Own,
                            *version,*source,*build,*manifestSha};
    const auto parsed=mi::LayoutManifest::read(std::cin,anchor);
    if (!parsed) return 3;
    constexpr auto abc="ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
    constexpr auto jkl="268f277c6d766d31334fda0f7a5533a185598d269e61c76a805870244828a5f1";
    const auto& roster=parsed->bundleRoster();
    const auto worker=parsed->workerDeclaration();
    if (roster[id::Role::binary]!=id::File{3,*mi::detail::digest<32>(abc)} ||
        worker.expectedImage!=id::File{3,*mi::detail::digest<32>(jkl)} ||
        worker.declaredInManifestSha256!=*manifestSha ||
        bool(roster[id::Role::plist])==windows || bool(roster[id::Role::codeResources])==windows ||
        roster[id::Role::pkgInfo]) return 4;
    std::puts("PASS C++ reader: independently anchored generated manifest");
    return 0;
}
