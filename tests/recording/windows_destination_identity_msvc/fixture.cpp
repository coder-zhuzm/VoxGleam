#include "core/recording/windows_destination_identity.hpp"
#include <cstdio>
#include <filesystem>
#include <stdexcept>

namespace dst=voxgleam::recording::windows_destination_identity;
namespace fs=std::filesystem;
void need(bool ok,const char* why) {if(!ok) throw std::runtime_error(why);}
int wmain(int argc,wchar_t** argv) try {
    if(argc!=2) return 2;
    const auto root=fs::path(argv[1]);
    auto first=dst::openExisting((root/ L"selected").native());
    auto repeated=dst::openExisting((root/ L"selected").native());
    auto another=dst::openExisting((root/ L"sibling").native());
    need(first.status==dst::Status::ready && first.directory && repeated.directory &&
         another.directory,"expected ordinary fixed NTFS directories");
    auto observed=first.directory->current();
    need(observed && another.directory->current() && repeated.directory->current()==observed &&
         another.directory->current()!=observed,"failed exact handle identity comparison");
    auto retained=std::move(*first.directory);
    need(!first.directory->current() && retained.current()==observed,"move lost or duplicated the directory handle");
    auto validFinal=dst::openExisting((root/ L"alias").native());
    need(validFinal.status==dst::Status::reparsePoint && !validFinal.directory,
         "final junction was not refused before target traversal");
    need(dst::openExisting((root/ L"file.txt").native()).status==dst::Status::notDirectory &&
         dst::openExisting((root/ L"absent").native()).status==dst::Status::openFailed,
         "regular file or missing directory misclassified");
    for(auto name:{L"relative",L"C:relative",L"C:\\",L"C:\\a\\..\\b",L"C:\\a\\.",
                   L"C:\\a\\.\\b",L"C:\\a\\b.",L"C:\\a\\b ",L"C:\\a\\b:stream",
                   L"C:\\a\\NUL.txt",L"C:\\a\\COM\u00b9",L"C:\\a\\",L"C:\\a\\\\b",
                   L"C:/a/b",L"\\\\server\\share\\test",L"\\\\?\\C:\\test",L"\\\\.\\pipe\\test"}) {
        const auto bad=dst::openExisting(name);
        need(bad.status==dst::Status::unsafeName && !bad.directory,"unsafe name reached OS directory resolve");
    }
    const wchar_t hidden[]{L'C',L':',L'\\',L'a',L'\0',L'b'};
    need(dst::openExisting({hidden,6}).status==dst::Status::unsafeName,"embedded NUL accepted");
    need(retained.current()==observed,"later denied probes changed the selected handle");
    std::puts("PASS NTFS directory handle identity: same/distinct ID, move-only lifetime, final junction/file/missing/name denied");
    return 0;
} catch(const std::exception& e) {
    std::fprintf(stderr,"FAIL %s\n",e.what());
    return 1;
}
