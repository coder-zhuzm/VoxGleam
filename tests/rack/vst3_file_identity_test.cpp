// No executable bytes, dynamic loader, worker, audio endpoint, or scene permission.
#include "core/rack/vst3_file_identity.hpp"
#include <chrono>
#include <cstdio>
#include <fstream>
#include <stdexcept>

namespace id=voxgleam::rack::scan::identity;
namespace fs=id::fs;
namespace {
void check(bool b,const char* msg) { if (!b) throw std::runtime_error(msg); }
id::File file(std::string_view hex) {
    id::File result{3,{}};
    const auto nibble=[](char c) {return c<='9'?c-'0':c-'a'+10;};
    for (std::size_t i=0;i<result.sha256.size();++i)
        result.sha256[i]=static_cast<std::uint8_t>((nibble(hex[2*i])<<4)|nibble(hex[2*i+1]));
    return result;
}
const auto abc=file("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
const auto def=file("cb8379ac2098aa165029e3938a51da0bcecfc008fd6795f401178647f96c5b34");
const auto ghi=file("50ae61e841fac4e8f9e40baf2ad36ec868922ea48368c18f9535e47db56dd7fb");
const auto jkl=file("268f277c6d766d31334fda0f7a5533a185598d269e61c76a805870244828a5f1");

struct Temp {
    fs::path dir;
    Temp() {
        const auto now=std::chrono::steady_clock::now().time_since_epoch().count();
        const auto root=fs::canonical(fs::temp_directory_path());
        for (unsigned i=0;i<12;++i) {
            auto attempted=root/("vg-id-fixture-"+std::to_string(now)+"-"+std::to_string(i));
            if (fs::create_directory(attempted)) { dir=std::move(attempted); return; }
        }
        throw std::runtime_error("test directory unavailable");
    }
    ~Temp() {std::error_code ignored; fs::remove_all(dir,ignored);}
    fs::path bundle(const char* name) const {
        return dir/name/fs::path(u8"selected \u4eba\u58f0")/"VoxGleam.vst3";
    }
};
void put(const fs::path& p,std::string_view data) {
    fs::create_directories(p.parent_path());
    std::ofstream stream(p,std::ios::binary|std::ios::trunc);
    stream.write(data.data(),static_cast<std::streamsize>(data.size())); stream.close();
    check(bool(stream),"prepare inert test contents");
}
void windows(const Temp& temp) {
    const auto p=temp.bundle("win"),q=temp.bundle("win-copy");
    const fs::path leaf="Contents/x86_64-win/VoxGleam.vst3";
    put(p/leaf,"abc");
    put(q/leaf,"abc");
    id::BuildRoster m{id::Layout::windowsX64Own};
    m[id::Role::binary]=abc;
    const auto picked=id::Selection::verify(p,m);
#ifdef _WIN32
    check(::GetDriveTypeW(p.root_path().c_str())==DRIVE_FIXED,"native runner is not using a fixed drive");
    check(!id::detail::localExact(fs::path(LR"(\\127.0.0.1\unused\VoxGleam.vst3)")),
          "UNC syntax was not rejected");
    std::puts("PASS Windows native fixed drive; UNC syntax rejected before OS path lookup");
#endif
    check(picked && picked->exactModule()==p && picked->binaryDigest()==abc.sha256,"exact inert Windows layout");
    check(id::Selection::verify(q,m) && id::Selection::verify(q,m)!=picked,"same bytes at another path are not same selection");
    check(id::Selection::verify(p,m)==picked,"stable check");
    check(!id::Selection::verify(p.filename(),m) && !id::Selection::verify(p/".."/p.filename(),m),
          "absolute canonical choice only");
    auto wrong=m;
    wrong[id::Role::binary]=def;
    check(!id::Selection::verify(p,wrong),"wrong build digest");
    put(p/leaf,"def");
    check(!id::Selection::verify(p,m),"replace with same length refused");
    put(p/leaf,"abcx");
    check(!id::Selection::verify(p,m),"trailing bytes refused");
    put(p/leaf,"abc");
    const auto extra=p/"Contents/x86_64-win/extra.dll";
    put(extra,"abc");
    check(!id::Selection::verify(p,m),"unlisted sibling refused");
    fs::remove(extra);
    std::error_code linkError;
    const auto external=temp.dir/"hardlinked";
    fs::create_hard_link(p/leaf,external,linkError);
    if (!linkError) {
        check(!id::Selection::verify(p,m),"hard-linked selected executable refused");
        fs::remove(external);
        std::puts("PASS native hard-link rejection");
    } else {
        check(linkError==std::errc::operation_not_permitted ||
              linkError==std::errc::operation_not_supported ||
              linkError==std::errc::permission_denied,"unexpected hard-link creation error");
        std::printf("SKIP native hard-link setup: %s (%d)\n",linkError.message().c_str(),linkError.value());
    }
#ifdef _WIN32
    const auto alias=temp.dir/"VoxGleam.vst3";
    std::error_code error;
    fs::create_directory_symlink(p,alias,error);
    if (!error) {
        check(!id::Selection::verify(alias,m),"native Windows symlink selection accepted");
        std::puts("PASS Windows native symlink rejection");
    } else {
        check(error.value()==ERROR_PRIVILEGE_NOT_HELD || error==std::errc::operation_not_permitted ||
              error==std::errc::operation_not_supported || error==std::errc::permission_denied,
              "unexpected Windows symlink creation error");
        std::printf("SKIP Windows symlink setup: %s (%d)\n",error.message().c_str(),error.value());
    }
#else
    const auto alias=temp.dir/"VoxGleam.vst3";
    fs::create_directory_symlink(p,alias);
    check(!id::Selection::verify(alias,m),"symlink selection refused");
    fs::remove(p/leaf);
    fs::create_symlink(q/leaf,p/leaf);
    check(!id::Selection::verify(p,m),"symlink member refused");
    fs::remove(p/leaf);
    fs::create_directory(p/leaf); // No read on non-regular members.
    check(!id::Selection::verify(p,m),"directory masquerading as binary refused");
    std::puts("PASS native directory/member symlink rejection");
#endif
}
void mac(const Temp& temp) {
    const auto p=temp.bundle("mac");
    const fs::path image="Contents/MacOS/VoxGleam",info="Contents/Info.plist",
        signature="Contents/_CodeSignature/CodeResources",pkg="Contents/PkgInfo";
    put(p/image,"abc"); put(p/info,"def"); put(p/signature,"ghi"); put(p/pkg,"jkl");
    id::BuildRoster m{id::Layout::macArm64Own};
    m[id::Role::binary]=abc; m[id::Role::plist]=def;
    check(!id::Selection::verify(p,m),"no unchecked optional members");
    m[id::Role::codeResources]=ghi; m[id::Role::pkgInfo]=jkl;
    const auto reviewed=id::Selection::verify(p,m);
#ifdef __APPLE__
    struct statfs volume{};
    check(::statfs(p.c_str(),&volume)==0 && (volume.f_flags&MNT_LOCAL),"native runner volume is not local");
    std::puts("PASS Apple native local volume (MNT_LOCAL)");
#endif
    check(reviewed && reviewed->binaryDigest()==abc.sha256,"whole trusted Mac roster");
    fs::create_directory(p/"Contents/Resources");
    const auto differentTree=id::Selection::verify(p,m);
    check(differentTree && differentTree!=reviewed,"optional known directory change also invalidates handoff");
    fs::remove(p/"Contents/Resources");
    check(id::Selection::verify(p,m)==reviewed,"same exact roster restored");
    put(p/info,"abc");
    check(!id::Selection::verify(p,m),"same binary with changed plist refused");
    put(p/info,"def");
    fs::remove(p/signature);
    check(!id::Selection::verify(p,m),"missing roster member refused");
    put(p/signature,"ghi");
    fs::create_directory(p/"Contents/Unlisted");
    check(!id::Selection::verify(p,m),"unlisted directory refused");
    fs::remove(p/"Contents/Unlisted");
    m[id::Role::plist].reset();
    check(!id::Selection::verify(p,m),"missing required manifest fact refused");
    m[id::Role::plist]=id::File{id::metadataLimit+1,def.sha256};
    check(!id::Selection::verify(p,m),"unbounded manifest refused before reading");
    m[id::Role::plist]=id::File{3,{}};
    check(!id::Selection::verify(p,m),"zero digest refused");
}
}

#ifdef _WIN32
int wmain(int argc,wchar_t** argv) try {
    static_assert(sizeof(void*)==8);
    if (argc==4 && std::wstring_view(argv[1])==L"--junction") {
        const fs::path junction(argv[2]);
        const auto flags=::GetFileAttributesW(junction.c_str());
        check(flags!=INVALID_FILE_ATTRIBUTES && flags&FILE_ATTRIBUTE_DIRECTORY &&
              flags&FILE_ATTRIBUTE_REPARSE_POINT,"runner did not create an actual reparse directory");
        const auto real=fs::canonical(fs::path(argv[3]))/"VoxGleam.vst3";
        check(fs::equivalent(junction/"VoxGleam.vst3",real),"different junction target");
        id::BuildRoster roster{id::Layout::windowsX64Own};
        roster[id::Role::binary]=abc;
        check(bool(id::Selection::verify(real,roster)),"reparse target itself was not a valid fixture");
        check(!id::Selection::verify(junction/"VoxGleam.vst3",roster),"accepted Windows reparse ancestor");
        std::puts("PASS Windows native reparse ancestor (junction target verified separately)");
        return 0;
    }
    check(argc==1,"unexpected fixture arguments");
#else
int main() try {
#endif
    const Temp temp;
    windows(temp); mac(temp);
    std::puts("PASS read-only first-party file identity: Win/Mac layouts, exact path, digest, roster, changed auxiliary members and aliases");
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr,"%s\n",e.what()); return 1;
}
