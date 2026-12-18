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
    need(fs::is_directory(root/L"selected"/L"nested"),"junction target fixture is missing");
    auto interposed=dst::openExisting((root/L"alias"/L"nested").native());
    need(interposed.status==dst::Status::reparsePoint && !interposed.directory,
         "intermediate junction was traversed");
    const auto parent=root/L"move-parent", leaf=parent/L"leaf", moved=root/L"move-aside";
    {
        // DELETE was granted first: our no-delete sharing must not pretend
        // it can lock this ancestor while the other handle is outstanding.
        const HANDLE h=CreateFileW(parent.c_str(),DELETE|FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
        need(h!=INVALID_HANDLE_VALUE,"fixture could not prepare pre-existing delete access");
        const auto blocked=dst::openExisting(leaf.native());
        (void)CloseHandle(h);
        need(blocked.status==dst::Status::openFailed && !blocked.directory,
             "pre-existing DELETE handle did not block ancestor acquisition");
    }
    std::optional<dst::FileIdentity> original;
    {
        auto locked=dst::openExisting(leaf.native());
        need(locked.directory.has_value(),"fixture could not retain all ancestor handles");
        original=locked.directory->current();
        need(original.has_value(),"ancestor pin lost leaf identity");
        const auto renamed=MoveFileExW(parent.c_str(),moved.c_str(),0);
        const auto error=GetLastError();
        need(!renamed && (error==ERROR_SHARING_VIOLATION || error==ERROR_ACCESS_DENIED) &&
             locked.directory->current()==original,"retained ancestor was replaceable");
    }
    need(MoveFileExW(parent.c_str(),moved.c_str(),0)!=0 &&
         fs::create_directories(leaf),"renaming the temporary ancestor should work after release");
    auto replacement=dst::openExisting(leaf.native());
    need(replacement.directory && replacement.directory->current() &&
         replacement.directory->current()!=original,"replaced ancestor reused old identity");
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
    std::puts("PASS rooted NTFS identity: intermediate/final reparse denied, pre-existing DELETE denied, ancestor rename blocked until release, replacement distinct");
    return 0;
} catch(const std::exception& e) {
    std::fprintf(stderr,"FAIL %s\n",e.what());
    return 1;
}
