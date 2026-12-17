#include "core/rack/vst3_install_manifest.hpp"
#include <chrono>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace mi=voxgleam::rack::scan::install;
namespace id=voxgleam::rack::scan::identity;
namespace fs=id::fs;
namespace {
const std::string_view win=R"MAN(VGINSTALL1
target windows-x64
version 0.1.0
source 3333333333333333333333333333333333333333
build bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb
bundle plugins/VoxGleam.vst3
part binary bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb 3 ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad
worker tools/voxgleam-vst3-scan-worker.exe bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb 3 268f277c6d766d31334fda0f7a5533a185598d269e61c76a805870244828a5f1
)MAN";
const std::string_view mac=R"MAN(VGINSTALL1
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
constexpr std::string_view winSha="13806435a44675e800f0c15563b6a07127d44dfe1c14d559d11c7f77ab705f74";
constexpr std::string_view macSha="38a38b3c7e0eb392c51baa6c12f491002bc30cc7308431f523f4ead74ff0de9e";
constexpr std::string_view build="bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
constexpr std::string_view changed="cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc";
constexpr std::string_view binary="ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
constexpr std::string_view worker="268f277c6d766d31334fda0f7a5533a185598d269e61c76a805870244828a5f1";

void check(bool ok,const char* why) { if (!ok) throw std::runtime_error(why); }
mi::Anchor anchor(id::Layout layout) {
    mi::Anchor out{layout,{0,1,0},{},{},{}};
    out.source.fill(0x33);
    out.build.fill(0xbb);
    out.manifestSha256=*mi::detail::digest<32>(layout==id::Layout::windowsX64Own?winSha:macSha);
    return out;
}
// Reseal adversarial test bytes only to verify strict parsing beyond the hash
// check. Real clients never compute their trust anchor from selected bytes.
mi::Anchor forGrammar(std::string_view bytes,id::Layout layout) {
    auto a=anchor(layout);
    voxgleam::recording::recovery::Sha256 sha;
    sha.update(std::span(bytes.data(),bytes.size()));
    a.manifestSha256=*mi::detail::digest<32>(sha.digest());
    return a;
}
std::string swapText(std::string src,std::string_view from,std::string_view to) {
    const auto i=src.find(from);
    check(i!=src.npos,"mutation source not found");
    src.replace(i,from.size(),to);
    return src;
}
std::string tokenWithNewBuild(std::string_view key) { return std::string(key)+" "+std::string(changed); }
std::string tokenWithBuild(std::string_view key) { return std::string(key)+" "+std::string(build); }

void valid() {
    std::istringstream input{std::string(win)};
    const auto parsed=mi::LayoutManifest::read(input,anchor(id::Layout::windowsX64Own));
    check(parsed && parsed->bundleRelativePath()=="plugins/VoxGleam.vst3" &&
          parsed->bundleRoster().layout==id::Layout::windowsX64Own &&
          parsed->bundleRoster()[id::Role::binary]==id::File{3,*mi::detail::digest<32>(binary)} &&
          !parsed->bundleRoster()[id::Role::plist] &&
          parsed->workerDeclaration().packageRelativePath=="tools/voxgleam-vst3-scan-worker.exe" &&
          parsed->workerDeclaration().expectedImage==id::File{3,*mi::detail::digest<32>(worker)} &&
          parsed->workerDeclaration().declaredInManifestSha256==parsed->manifestSha256() &&
          parsed->manifestSha256()==anchor(id::Layout::windowsX64Own).manifestSha256,
          "exact Windows manifest and independent worker declaration");

    const auto parsedMac=mi::LayoutManifest::parse(mac,anchor(id::Layout::macArm64Own));
    check(parsedMac && parsedMac->bundleRoster().layout==id::Layout::macArm64Own &&
          parsedMac->bundleRelativePath()=="VoxGleam.app/Contents/PlugIns/VoxGleam.vst3" &&
          parsedMac->bundleRoster()[id::Role::plist] &&
          parsedMac->bundleRoster()[id::Role::codeResources] &&
          !parsedMac->bundleRoster()[id::Role::pkgInfo] &&
          parsedMac->workerDeclaration().declaredInManifestSha256==parsedMac->manifestSha256() &&
          parsedMac->manifestSha256()!=parsed->workerDeclaration().declaredInManifestSha256 &&
          parsedMac->workerDeclaration().packageRelativePath==
            "VoxGleam.app/Contents/Helpers/voxgleam-vst3-scan-worker",
          "exact Mac mandatory and explicit optional data");

    const auto withoutOptional=swapText(std::string(mac),tokenWithBuild("part code-resources")+
        " 3 50ae61e841fac4e8f9e40baf2ad36ec868922ea48368c18f9535e47db56dd7fb\n","");
    check(bool(mi::LayoutManifest::parse(withoutOptional,forGrammar(withoutOptional,id::Layout::macArm64Own))),
          "explicit optional omission");
}
void anchoredAndStrict() {
    const auto layout=id::Layout::windowsX64Own;
    auto a=anchor(layout);
    const auto mustRefuse=[&](std::string_view mutated,const char* caseName) {
        check(!mi::LayoutManifest::parse(mutated,forGrammar(mutated,layout)),caseName);
    };
    const auto foreign=swapText(std::string(win),worker,"50ae61e841fac4e8f9e40baf2ad36ec868922ea48368c18f9535e47db56dd7fb");
    check(!mi::LayoutManifest::parse(foreign,a),"worker substitution refused by pre-reviewed manifest SHA");
    auto wrong=a; ++wrong.version[2];
    check(!mi::LayoutManifest::parse(win,wrong),"wrong caller version");
    wrong=a; ++wrong.source[0];
    check(!mi::LayoutManifest::parse(win,wrong),"wrong caller source");
    wrong=a; ++wrong.build[0];
    check(!mi::LayoutManifest::parse(win,wrong),"wrong caller build");
    wrong=a; wrong.layout=id::Layout::macArm64Own;
    check(!mi::LayoutManifest::parse(win,wrong),"wrong caller architecture even with valid manifest hash");
    wrong=a; wrong.manifestSha256.fill(0);
    check(!mi::LayoutManifest::parse(win,wrong),"missing independent digest");
    wrong=a; wrong.build.fill(0);
    check(!mi::LayoutManifest::parse(win,wrong),"missing independent build");

    const std::string workerKey="worker tools/voxgleam-vst3-scan-worker.exe";
    mustRefuse(swapText(std::string(win),tokenWithBuild("part binary"),tokenWithNewBuild("part binary")),"mixed binary build");
    mustRefuse(swapText(std::string(win),tokenWithBuild(workerKey),tokenWithNewBuild(workerKey)),"mixed worker build");
    mustRefuse(swapText(std::string(win),workerKey,"worker ../../different-worker.exe"),"relative escape");
    mustRefuse(swapText(std::string(win),workerKey,"worker //host/share/worker.exe"),"UNC worker declaration");
    mustRefuse(swapText(std::string(win),"plugins/VoxGleam.vst3","plugins/../VoxGleam.vst3"),"alternate bundle root");
    mustRefuse(swapText(std::string(win),"part binary ","part UNKNOWN "),"unknown part");
    mustRefuse(swapText(std::string(win),"version 0.1.0","version 0.01.0"),"noncanonical version");
    mustRefuse(swapText(std::string(win),"version 0.1.0","version 0.65536.0"),"version overflow");
    mustRefuse(swapText(std::string(win),"target windows-x64","target windows-arm64"),"unsupported architecture");
    mustRefuse(swapText(std::string(win),"target windows-x64","target windows-x64\nload yes"),"unrecognized approval field");
    mustRefuse(swapText(std::string(win),"VGINSTALL1","VGINSTALL2"),"unknown schema");
    mustRefuse(swapText(std::string(win),tokenWithBuild(workerKey)+" 3",tokenWithBuild(workerKey)+" 16777217"),"oversize worker");
    mustRefuse(swapText(std::string(win),tokenWithBuild("part binary")+" 3",tokenWithBuild("part binary")+" 03"),"noncanonical size");
    mustRefuse(swapText(std::string(win),tokenWithBuild("part binary")+" 3",tokenWithBuild("part binary")+" 18446744073709551616"),"overflow part size");
    mustRefuse(swapText(std::string(win),worker,binary),"worker and module cannot be the same content");
    mustRefuse(swapText(std::string(win),worker,std::string(64,'0')),"worker digest is not a zero sentinel");
    mustRefuse(swapText(std::string(win),worker,"\xE2\x80\xAE"+std::string(worker)),"non-ascii spoofing bytes");
    mustRefuse(std::string(win)+"\n","trailing field or blank line");
    mustRefuse(win.substr(0,win.size()-1),"missing final LF");
    mustRefuse(swapText(std::string(win),"VGINSTALL1\n","VGINSTALL1\r\n"),"CRLF is not the canonical wire format");
    mustRefuse(swapText(std::string(win),"bundle ",std::string{"bundle\0 ",8}),"embedded nul");
    mustRefuse(swapText(std::string(win),"version ","version  "),"multiple spaces");
    const auto withoutPlist=swapText(std::string(mac),tokenWithBuild("part plist")+
        " 3 cb8379ac2098aa165029e3938a51da0bcecfc008fd6795f401178647f96c5b34\n","");
    check(!mi::LayoutManifest::parse(withoutPlist,forGrammar(withoutPlist,id::Layout::macArm64Own)),"required Mac plist missing");
    const auto mixedMac=swapText(std::string(mac),tokenWithBuild("part code-resources"),
                                 tokenWithNewBuild("part code-resources"));
    check(!mi::LayoutManifest::parse(mixedMac,forGrammar(mixedMac,id::Layout::macArm64Own)),"mixed optional build");
    const auto reversed=swapText(swapText(std::string(mac),"part plist ","part PLACEHOLDER "),
                         "part code-resources ","part plist ");
    const auto outOfOrder=swapText(reversed,"part PLACEHOLDER ","part code-resources ");
    check(!mi::LayoutManifest::parse(outOfOrder,forGrammar(outOfOrder,id::Layout::macArm64Own)),"out of order part lines");
    const auto duplicate=swapText(std::string(mac),"part code-resources ","part plist ");
    check(!mi::LayoutManifest::parse(duplicate,forGrammar(duplicate,id::Layout::macArm64Own)),"duplicate part role");

    std::istringstream excessive{std::string(mi::manifestLimit+64,'X')};
    check(!mi::LayoutManifest::read(excessive,a) &&
          excessive.gcount()==static_cast<std::streamsize>(mi::manifestLimit+1),"bounded stream read");
    std::istringstream broken{std::string(win)};
    broken.setstate(std::ios::badbit);
    check(!mi::LayoutManifest::read(broken,a),"unreadable stream fails closed");
}
void inspectionHandoff() {
    const auto reviewed=mi::LayoutManifest::parse(win,anchor(id::Layout::windowsX64Own));
    check(bool(reviewed),"layout parsed before choice");
    const auto clock=std::chrono::steady_clock::now().time_since_epoch().count();
    const auto dir=fs::canonical(fs::temp_directory_path())/("vg-install-declaration-"+std::to_string(clock));
    check(fs::create_directory(dir),"exclusive synthetic directory");
    struct Cleanup {
        fs::path dir;
        ~Cleanup() {std::error_code ignored; fs::remove_all(dir,ignored);}
    } cleanup{dir};
    const auto package=dir/fs::path(reviewed->bundleRelativePath());
    const auto module=package/"Contents/x86_64-win/VoxGleam.vst3";
    fs::create_directories(module.parent_path());
    const auto put=[&](std::string_view text) {
        std::ofstream output(module,std::ios::binary);
        output.write(text.data(),static_cast<std::streamsize>(text.size()));
        output.close();
        check(bool(output),"synthetic module marker");
    };
    put("abc");
    const auto identity=id::Selection::verify(package,reviewed->bundleRoster());
    check(identity && identity->exactModule()==package &&
          identity->binaryDigest()==reviewed->bundleRoster()[id::Role::binary]->sha256 &&
          !fs::exists(dir/fs::path(reviewed->workerDeclaration().packageRelativePath)),
          "selection is inspectable without opening, resolving or requiring a worker");
    put("def");
    check(!id::Selection::verify(package,reviewed->bundleRoster()),"handed-off roster rejects substituted data");
}
}

int main() try {
    valid();
    anchoredAndStrict();
    inspectionHandoff();
    std::puts("PASS anchored VST3 layout: two exact profiles, strict schema/build/size, separate worker declaration, read-only file identity handoff");
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr,"%s\n",e.what());
    return 1;
}
