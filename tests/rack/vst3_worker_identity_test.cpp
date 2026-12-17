#include "core/rack/vst3_worker_identity.hpp"
#include <chrono>
#include <cstdio>
#include <fstream>
#include <stdexcept>

namespace mi=voxgleam::rack::scan::install;
namespace id=voxgleam::rack::scan::identity;
namespace fs=id::fs;
using mi::WorkerCheck;

namespace {
constexpr std::string_view windowsManifest=R"MAN(VGINSTALL1
target windows-x64
version 0.1.0
source 3333333333333333333333333333333333333333
build bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb
bundle plugins/VoxGleam.vst3
part binary bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb 3 ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad
worker tools/voxgleam-vst3-scan-worker.exe bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb 3 268f277c6d766d31334fda0f7a5533a185598d269e61c76a805870244828a5f1
)MAN";
constexpr std::string_view appleManifest=R"MAN(VGINSTALL1
target macos27-arm64
version 0.1.0
source 3333333333333333333333333333333333333333
build bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb
bundle VoxGleam.app/Contents/PlugIns/VoxGleam.vst3
part binary bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb 3 ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad
part plist bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb 3 cb8379ac2098aa165029e3938a51da0bcecfc008fd6795f401178647f96c5b34
part code-resources bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb 3 50ae61e841fac4e8f9e40baf2ad36ec868922ea48368c18f9535e47db56dd7fb
worker VoxGleam.app/Contents/Helpers/voxgleam-vst3-scan-worker bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb 3 268f277c6d766d31334fda0f7a5533a185598d269e61c76a805870244828a5f1
)MAN";

void check(bool ok,const char* why) { if (!ok) throw std::runtime_error(why); }

mi::Anchor anchor(id::Layout layout) {
    mi::Anchor selected{layout,{0,1,0},{},{},{}};
    selected.source.fill(0x33);
    selected.build.fill(0xbb);
    selected.manifestSha256=*mi::detail::digest<32>(layout==id::Layout::windowsX64Own
        ?"13806435a44675e800f0c15563b6a07127d44dfe1c14d559d11c7f77ab705f74"
        :"38a38b3c7e0eb392c51baa6c12f491002bc30cc7308431f523f4ead74ff0de9e");
    return selected;
}

struct Temp {
    fs::path root;
    explicit Temp(const fs::path& base=fs::canonical(fs::temp_directory_path())) {
        const auto clock=std::chrono::steady_clock::now().time_since_epoch().count();
        for (unsigned i=0;i<8;++i) {
            const auto picked=base/("vg-worker-identity-"+std::to_string(clock)+"-"+std::to_string(i));
            if (fs::create_directory(picked)) {root=picked; break;}
        }
        check(!root.empty(),"exclusive fixture directory");
    }
    ~Temp() {std::error_code ignored; fs::remove_all(root,ignored);}
};

void write(const fs::path& file,std::string_view payload) {
    fs::create_directories(file.parent_path());
    std::ofstream out(file,std::ios::binary);
    out.write(payload.data(),static_cast<std::streamsize>(payload.size())); out.close();
    check(bool(out),"create inert data file");
}
bool windowsSymlinkUnavailable(const std::error_code& error) {
#ifdef _WIN32
    return error.value()==ERROR_PRIVILEGE_NOT_HELD ||
        error==std::errc::permission_denied || error==std::errc::operation_not_permitted ||
        error==std::errc::operation_not_supported;
#else
    (void)error;
    return false;
#endif
}

void manualSlot(const Temp& temp,id::Layout target,const char* tag) {
    const auto trust=anchor(target);
    const auto manifest=mi::LayoutManifest::parse(target==id::Layout::windowsX64Own?windowsManifest:appleManifest,trust);
    check(bool(manifest),"reviewed synthetic manifest SHA and layout");
    const auto other=anchor(target==id::Layout::windowsX64Own?id::Layout::macArm64Own:id::Layout::windowsX64Own);
    check(mi::checkInstalledWorkerBytes({},*manifest,other.manifestSha256)==WorkerCheck::differentManifest,
          "different trusted manifest refused before path use");
    const auto checkAt=[&](const fs::path& root) {
        return mi::checkInstalledWorkerBytes(root,*manifest,trust.manifestSha256);
    };
    const auto missingRoot=temp.root/"missing";
    check(checkAt(missingRoot)==WorkerCheck::invalidRoot,"missing explicit root");
    check(checkAt(temp.root.root_path())==WorkerCheck::invalidRoot,"filesystem or drive root is never an installation choice");
    const auto root=temp.root/tag;
    const auto workerSlot=root/fs::path(manifest->workerDeclaration().packageRelativePath);
    write(root/"same-worker-at-wrong-location","jkl");
    check(checkAt(root)==WorkerCheck::invalidWorker,"no fallback lookup");
    write(workerSlot,"jlm");
    check(checkAt(root)==WorkerCheck::invalidWorker,"same length substituted bytes");
    write(workerSlot,"jklx");
    check(checkAt(root)==WorkerCheck::invalidWorker,"wrong length");
    write(workerSlot,"jkl");
    check(checkAt(root.filename())==WorkerCheck::invalidRoot &&
          checkAt(root/".."/root.filename())==WorkerCheck::invalidRoot,"explicit canonical local root only");
    check(checkAt(root/"same-worker-at-wrong-location")==WorkerCheck::invalidRoot,"file is not a selected installation root");
    check(checkAt(root)==WorkerCheck::byteMatch &&
          !fs::exists(root/fs::path(manifest->bundleRelativePath())),
          "matching data in fixed slot, no probe or required access to sibling plugin");
    std::ifstream bytes(workerSlot,std::ios::binary);
    check(std::string(std::istreambuf_iterator<char>(bytes),{})=="jkl","worker byte snapshot did not rewrite the selected data");
    bytes.close();

    // An identical file with another filesystem name is not a private file.
    const auto duplicate=temp.root/(std::string(tag)+"-hardlink");
    std::error_code linkError;
    fs::create_hard_link(workerSlot,duplicate,linkError);
    if (!linkError) {
        check(checkAt(root)==WorkerCheck::invalidWorker,"hard-linked worker counterpart refused");
        fs::remove(duplicate);
        std::puts("PASS worker hard-link rejection");
    } else {
        check(linkError==std::errc::permission_denied || linkError==std::errc::operation_not_supported ||
              linkError==std::errc::operation_not_permitted,"unexpected hard-link creation error");
        std::printf("SKIP hard-link setup (%d)\n",linkError.value());
    }
    const auto copy=temp.root/(std::string(tag)+"-other-source");
    write(copy,"jkl");
    fs::remove(workerSlot);
    std::error_code error;
    fs::create_symlink(copy,workerSlot,error);
    if (!error) {
        check(checkAt(root)==WorkerCheck::invalidWorker,"symbolic worker refused");
        fs::remove(workerSlot);
        std::puts("PASS worker file symlink rejection");
    } else {
        check(windowsSymlinkUnavailable(error),"unexpected symlink creation error");
        std::printf("SKIP file symlink setup (%d)\n",error.value());
    }
    const auto realRoot=temp.root/(std::string(tag)+"-alias-target");
    fs::rename(root,realRoot);
    fs::create_directory_symlink(realRoot,root,error);
    if (!error) {
        write(realRoot/fs::path(manifest->workerDeclaration().packageRelativePath),"jkl");
        check(checkAt(realRoot)==WorkerCheck::byteMatch,"valid fixture target before alias check");
        check(checkAt(root)==WorkerCheck::invalidRoot,"aliased selected root refused even with valid worker bytes");
        fs::remove(root);
        std::puts("PASS selected installation symlink rejection");
    } else {
        check(windowsSymlinkUnavailable(error),"unexpected directory symlink creation error");
        std::printf("SKIP root symlink setup (%d)\n",error.value());
    }
    fs::rename(realRoot,root);
    write(workerSlot,"jkl");
    const auto parent=workerSlot.parent_path();
    const auto redirected=temp.root/(std::string(tag)+"-aliased-slot-parent");
    fs::rename(parent,redirected);
    fs::create_directory_symlink(redirected,parent,error);
    if (!error) {
        check(fs::equivalent(workerSlot,redirected/workerSlot.filename()) &&
              checkAt(root)==WorkerCheck::invalidWorker,"worker through a redirected ancestor refused");
        fs::remove(parent);
        std::puts("PASS worker directory ancestor symlink rejection");
    } else {
        check(windowsSymlinkUnavailable(error),"unexpected ancestor symlink creation error");
        std::printf("SKIP parent symlink setup (%d)\n",error.value());
    }
    fs::rename(redirected,parent);

    if (fs::exists(workerSlot)) fs::remove(workerSlot);
    fs::create_directory(workerSlot);
    check(checkAt(root)==WorkerCheck::invalidWorker,"directory in reserved file slot refused");
    fs::remove(workerSlot);
#ifndef _WIN32
    check(::mkfifo(workerSlot.c_str(),0600)==0,"create synthetic non-regular object");
    check(checkAt(root)==WorkerCheck::invalidWorker,"FIFO refused before a content read");
    fs::remove(workerSlot);
#endif
}
}

int main() try {
#ifdef __linux__
    // The verifier intentionally rejects overlay/network/unknown mounts.
    // Keep the test usable in container CI without widening that policy.
    std::error_code findError;
    const auto usual=fs::temp_directory_path(findError);
    const auto fixtureBase=[&]() -> std::optional<fs::path> {
        for(const auto& path: {findError ? fs::path{} : usual, fs::path("/dev/shm")}) {
            if (path.empty()) continue;
            std::error_code error;
            const auto actual=fs::canonical(path,error);
            if (!error && mi::local_worker::observe(actual,true) && ::access(actual.c_str(),W_OK|X_OK)==0)
                return actual;
        }
        return {};
    }();
    if(!fixtureBase) {
        std::puts("SKIP no writable supported local filesystem for worker file fixture");
        return 77;
    }
    const Temp temp(*fixtureBase);
#else
    const Temp temp;
#endif
    manualSlot(temp,id::Layout::windowsX64Own,"windows");
    manualSlot(temp,id::Layout::macArm64Own,"apple");
    std::puts("PASS anchored worker byte check: exact local slot, same manifest, non-regular and substituted-data rejection");
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr,"%s\n",e.what());
    return 1;
}
