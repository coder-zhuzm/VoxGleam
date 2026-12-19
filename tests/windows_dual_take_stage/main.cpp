// Disposable fixed-NTFS proof only. No product or Windows capture entrypoint,
// chooser authority, arbitrary paths, concurrency, or power-loss guarantees.
#include "core/recording/windows_raw_stage.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <random>
#include <stdexcept>
#include <string>

namespace {
namespace st=voxgleam::recording::windows_raw_stage;
namespace nt=st::detail;
namespace fs=std::filesystem;
using nt::Handle;
constexpr wchar_t stagingName[]=L".fixture-stage";
constexpr wchar_t finalName[]=L"take";
constexpr wchar_t rawName[]=L"raw.wav";
constexpr wchar_t wetName[]=L"wet.wav";

void require(bool ok,const char* why) {if(!ok) throw std::runtime_error(why);}
struct Temp {
    fs::path path;
    Temp() {
        const auto parent=fs::canonical(fs::temp_directory_path());
        std::random_device rand;
        for(unsigned i=0;i<12;++i) {
            auto p=parent/("voxgleam-two-stems-"+std::to_string(rand()));
            if(fs::create_directory(p)){path=std::move(p);return;}
        }
        throw std::runtime_error("disposable temporary root");
    }
    ~Temp(){std::error_code error;fs::remove_all(path,error);}
};
Handle pinFixtureRoot(const fs::path& p) {
    return Handle(CreateFileW(p.c_str(),FILE_READ_ATTRIBUTES|FILE_LIST_DIRECTORY|FILE_TRAVERSE|
            FILE_ADD_SUBDIRECTORY|SYNCHRONIZE,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,
            OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
}
template<std::size_t N>
Handle relative(HANDLE root,const wchar_t (&name)[N],bool directory,bool create) {
    // Never pass path components or FILE_OPEN_IF. This call is private and
    // only uses the three fixed leaves above. A create must report FILE_CREATED.
    const auto fn=nt::ntFunction<nt::NtCreate>("NtCreateFile");
    if(!fn || (directory && !create)) return Handle{};
    wchar_t copy[N]{};
    std::copy_n(name,N,copy);
    UNICODE_STRING leaf{static_cast<USHORT>(sizeof(copy)-sizeof(wchar_t)),
                        static_cast<USHORT>(sizeof(copy)),copy};
    constexpr ULONG caseInsensitive=0x40u,dontReparse=0x1000u;
    OBJECT_ATTRIBUTES attr{sizeof(OBJECT_ATTRIBUTES),root,&leaf,caseInsensitive|dontReparse,nullptr,nullptr};
    constexpr ULONG syncNonAlert=0x20u,dirOnly=0x1u,nonDirectory=0x40u,openReparsePoint=0x00200000u;
    constexpr ULONG newOnly=2u,existingOnly=1u;
    const ACCESS_MASK access=FILE_READ_ATTRIBUTES|DELETE|SYNCHRONIZE |
        (directory?(FILE_LIST_DIRECTORY|FILE_ADD_FILE|FILE_TRAVERSE):(create?GENERIC_WRITE:0u));
    // PUBLIC MSDN lists syncNonAlert with dirOnly, not openReparsePoint.
    // The dir-only case CREATES a new name under a held plain fixture root.
    const ULONG options=syncNonAlert|(directory?dirOnly:(nonDirectory|openReparsePoint));
    HANDLE result{};
    IO_STATUS_BLOCK io{};
    const auto status=fn(&result,access,&attr,&io,nullptr,FILE_ATTRIBUTE_NORMAL,
        directory?(FILE_SHARE_READ|FILE_SHARE_WRITE):0,create?newOnly:existingOnly,options,nullptr,0);
    Handle owned(result);
    if(status!=0 || !owned || (create && io.Information!=2u)) return Handle{};
    return owned;
}

bool identifyRegular(HANDLE file,FILE_ID_INFO& id) {
    FILE_ATTRIBUTE_TAG_INFO shape{};
    FILE_STANDARD_INFO size{};
    return GetFileType(file)==FILE_TYPE_DISK &&
        GetFileInformationByHandleEx(file,FileAttributeTagInfo,&shape,sizeof(shape)) &&
        !(shape.FileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)) && !shape.ReparseTag &&
        GetFileInformationByHandleEx(file,FileStandardInfo,&size,sizeof(size)) &&
        !size.Directory && !size.DeletePending && size.NumberOfLinks==1 &&
        GetFileInformationByHandleEx(file,FileIdInfo,&id,sizeof(id));
}
bool same(const FILE_ID_INFO& a,const FILE_ID_INFO& b) {
    return a.VolumeSerialNumber==b.VolumeSerialNumber &&
        std::memcmp(a.FileId.Identifier,b.FileId.Identifier,sizeof(a.FileId.Identifier))==0;
}
struct File {
    HANDLE handle{};
    FILE_ID_INFO id{};
    bool created{},identified{},sealed{};
    ~File(){if(handle) (void)CloseHandle(handle);}
    File()=default;
    File(const File&)=delete; File& operator=(const File&)=delete;

    template<std::size_t N>
    bool write(HANDLE dir,const wchar_t (&leaf)[N],std::span<const char> wav) {
        auto file=relative(dir,leaf,false,true);
        if(!file) return false;
        if(!DuplicateHandle(GetCurrentProcess(),file.get(),GetCurrentProcess(),&handle,0,FALSE,DUPLICATE_SAME_ACCESS)) {
            (void)nt::deleteOnClose(file.get());
            return false;
        }
        created=true;
        identified=identifyRegular(handle,id);
        // This test proof accepts complete, bounded synthetic WAV byte spans,
        // not arbitrary file paths, streams, or production take receipts.
        if(!identified || wav.empty() || wav.size()>4096) return false;
        DWORD wrote{};
        return WriteFile(handle,wav.data(),static_cast<DWORD>(wav.size()),&wrote,nullptr) &&
            wrote==static_cast<DWORD>(wav.size());
    }
    bool seal() {
        if(!handle || !FlushFileBuffers(handle) || !CloseHandle(handle)) return false;
        handle=nullptr;sealed=true;return true;
    }
    template<std::size_t N>
    bool erase(HANDLE dir,const wchar_t (&leaf)[N]) {
        if(!created) return true;
        if(handle) {
            if(!nt::deleteOnClose(handle) || !CloseHandle(handle)) return false;
            handle=nullptr;return true;
        }
        // Directory rename requires both child file handles closed; cleanup
        // of a rejected sealed candidate must never remove another file.
        auto file=relative(dir,leaf,false,false);
        FILE_ID_INFO reopened{};
        return identified && file && identifyRegular(file.get(),reopened) && same(id,reopened) &&
            nt::deleteOnClose(file.get());
    }
};

bool onlyExpectedNames(HANDLE directory) {
    bool raw=false,wet=false;
    constexpr auto nameAt=offsetof(FILE_ID_BOTH_DIR_INFO,FileName);
    for(unsigned page=0;page<3;++page) {
        alignas(8) std::array<std::byte,4096> bytes{};
        const auto kind=page?FileIdBothDirectoryInfo:FileIdBothDirectoryRestartInfo;
        if(!GetFileInformationByHandleEx(directory,kind,bytes.data(),static_cast<DWORD>(bytes.size())))
            return GetLastError()==ERROR_NO_MORE_FILES && raw && wet;
        for(std::size_t i=0;i<bytes.size();) {
            const auto remain=bytes.size()-i;
            if(remain<nameAt) return false;
            DWORD next{},length{},attr{};
            std::memcpy(&next,bytes.data()+i+offsetof(FILE_ID_BOTH_DIR_INFO,NextEntryOffset),sizeof(next));
            std::memcpy(&length,bytes.data()+i+offsetof(FILE_ID_BOTH_DIR_INFO,FileNameLength),sizeof(length));
            std::memcpy(&attr,bytes.data()+i+offsetof(FILE_ID_BOTH_DIR_INFO,FileAttributes),sizeof(attr));
            const auto extent=next?static_cast<std::size_t>(next):remain;
            if(extent>remain || extent<nameAt || (next && next%8) ||
               !length || length%sizeof(wchar_t) || length>extent-nameAt ||
               length>sizeof(rawName)-sizeof(wchar_t)) return false;
            wchar_t name[std::size(rawName)]{};
            std::memcpy(name,bytes.data()+i+nameAt,length);
            const std::wstring_view leaf(name,length/sizeof(wchar_t));
            if(leaf!=L"." && leaf!=L"..") {
                if(attr&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)) return false;
                if(leaf==rawName && !raw) raw=true;
                else if(leaf==wetName && !wet) wet=true;
                else return false;
            }
            if(!next) break;
            i+=next;
            if(i==bytes.size()) return false;
        }
    }
    return false;
}

template<std::size_t N>
bool stillOwned(HANDLE dir,const wchar_t (&name)[N],const File& slot) {
    auto check=relative(dir,name,false,false);
    FILE_ID_INFO now{};
    return slot.identified && check && identifyRegular(check.get(),now) && same(slot.id,now);
}

class Group final {
public:
    explicit Group(HANDLE pin) {
        if(!nt::fixedNtfs(pin)) return;
        HANDLE duplicate{};
        if(!DuplicateHandle(GetCurrentProcess(),pin,GetCurrentProcess(),&duplicate,0,FALSE,DUPLICATE_SAME_ACCESS)) return;
        parent_.reset(duplicate);
        const auto dir=relative(parent_.get(),stagingName,true,true);
        if(!dir) return;
        // Own the one new staging directory; never reopen it by name.
        HANDLE stage{};
        if(!DuplicateHandle(GetCurrentProcess(),dir.get(),GetCurrentProcess(),&stage,0,FALSE,DUPLICATE_SAME_ACCESS)) {
            (void)nt::deleteOnClose(dir.get());return;
        }
        directory_.reset(stage);
    }
    ~Group(){if(directory_ && !saved_) (void)abandon();}
    Group(const Group&)=delete;Group& operator=(const Group&)=delete;
    bool ready() const {return directory_ && nt::plainDirectory(directory_.get());}
    bool stage(std::span<const char> raw,std::span<const char> wet) {
        if(!ready() || attempted_) return false;
        attempted_=true;
        return raw_.write(directory_.get(),rawName,raw) &&
               wet_.write(directory_.get(),wetName,wet) && raw_.seal() && wet_.seal();
    }
    bool abandon() {
        if(saved_ || !directory_) return false;
        const bool rawRemoved=raw_.erase(directory_.get(),rawName);
        const bool wetRemoved=wet_.erase(directory_.get(),wetName);
        const bool empty=(rawRemoved && wetRemoved && nt::deleteOnClose(directory_.get()));
        directory_.reset();
        return empty;
    }
    bool publish(bool scopeStillCurrent) {
        if(commitTried_) return false;
        commitTried_=true;
        if(!ready() || !scopeStillCurrent || !raw_.sealed || !wet_.sealed ||
           !nt::plainDirectory(parent_.get()) || !onlyExpectedNames(directory_.get()) ||
           !stillOwned(directory_.get(),rawName,raw_) || !stillOwned(directory_.get(),wetName,wet_)) return false;
        const auto rename=nt::ntFunction<nt::NtSet>("NtSetInformationFile");
        if(!rename) return false;
        // Microsoft documents NULL RootDirectory + a simple leaf as a
        // same-parent rename. Parent and source are held without delete
        // sharing; there is no textual reopen, replacement, or copy fallback.
        constexpr auto offset=offsetof(nt::NativeRename,name);
        alignas(nt::NativeRename) std::byte bytes[sizeof(nt::NativeRename)+sizeof(finalName)]{};
        auto* info=::new(static_cast<void*>(bytes)) nt::NativeRename{};
        info->replaceIfExists=FALSE;
        info->root=nullptr;
        info->nameLength=static_cast<ULONG>(sizeof(finalName)-sizeof(wchar_t));
        std::memcpy(bytes+offset,finalName,sizeof(finalName));
        constexpr ULONG legacyRename=10u;
        IO_STATUS_BLOCK io{};
        nativeStatus=static_cast<ULONG>(rename(directory_.get(),&io,bytes,static_cast<ULONG>(sizeof(bytes)),legacyRename));
        if(nativeStatus!=0) return false;
        saved_=true;
        return true;
    }
    ULONG nativeStatus{};
private:
    Handle parent_,directory_;
    File raw_,wet_;
    bool attempted_{},commitTried_{},saved_{};
};

constexpr std::array<char,48> rawBytes={
    'R','I','F','F',40,0,0,0,'W','A','V','E','f','m','t',' ',16,0,0,0,
    1,0,1,0,static_cast<char>(0x80),static_cast<char>(0xbb),0,0,
    static_cast<char>(0x80),0x32,2,0,3,0,24,0,'d','a','t','a',3,0,0,0,0x12,0x34,0x56,0};
constexpr std::array<char,50> wetBytes={
    'R','I','F','F',42,0,0,0,'W','A','V','E','f','m','t',' ',16,0,0,0,
    1,0,2,0,static_cast<char>(0x80),static_cast<char>(0xbb),0,0,
    0,0x65,4,0,6,0,24,0,'d','a','t','a',6,0,0,0,0x21,0x43,0x65,0x10,0x32,0x54};
std::string read(const fs::path& name) {
    std::ifstream in(name,std::ios::binary);
    require(in.is_open(),"verification read");
    return {std::istreambuf_iterator<char>(in),std::istreambuf_iterator<char>()};
}
void verify(const fs::path& take) {
    require(read(take/rawName)==std::string(rawBytes.data(),rawBytes.size()) &&
            read(take/wetName)==std::string(wetBytes.data(),wetBytes.size()) &&
            std::distance(fs::directory_iterator(take),fs::directory_iterator{})==2,
            "each published PCM24 stem must be exact, with no extra children");
}
void run() {
    {
        Temp t;
        auto pinned=pinFixtureRoot(t.path); Group g(pinned.get());
        pinned.reset();
        require(g.ready() && g.stage(rawBytes,wetBytes),"paired files must stage and both close");
        require(!fs::exists(t.path/finalName),"no published directory before commit");
        if(!g.publish(true)) throw std::runtime_error("same-parent directory rename NTSTATUS="+std::to_string(g.nativeStatus));
        require(!fs::exists(t.path/stagingName) && !g.publish(true) && !g.abandon(),"rename is single shot");
        verify(t.path/finalName);
    }
    {
        Temp t;
        auto pinned=pinFixtureRoot(t.path); Group g(pinned.get());
        require(g.ready() && g.stage(rawBytes,wetBytes),"staged collision candidate");
        require(fs::create_directory(t.path/finalName),"fresh late collision");
        {std::ofstream marker(t.path/finalName/L"marker");marker<<"original";require(bool(marker),"write late marker");}
        require(!g.publish(true) && g.nativeStatus!=0 && g.abandon(),"late name collision refuses and abandons");
        require(read(t.path/finalName/L"marker")=="original" && !fs::exists(t.path/finalName/rawName) &&
                !fs::exists(t.path/finalName/wetName) && !fs::exists(t.path/stagingName),"collision changed final");
    }
    {
        Temp t;
        auto pinned=pinFixtureRoot(t.path); Group failed(pinned.get());
        require(failed.ready() && !failed.stage(rawBytes,{}) && !failed.publish(true) &&
                failed.abandon() && !fs::exists(t.path/finalName) && !fs::exists(t.path/stagingName),
                "failed second stem did not cleanly veto whole group");
        Group revoked(pinned.get());
        require(revoked.stage(rawBytes,wetBytes) && !revoked.publish(false) &&
                !revoked.publish(true) && revoked.abandon() &&
                !fs::exists(t.path/finalName) && !fs::exists(t.path/stagingName),
                "withdrawn scope did not veto whole group");
    }
    {
        Temp t;
        auto pinned=pinFixtureRoot(t.path); Group g(pinned.get());
        require(g.stage(rawBytes,wetBytes),"staged pair for extra-child test");
        const auto marker=t.path/stagingName/L"note";
        {std::ofstream note(marker);note<<"unrelated";require(bool(note),"write unrelated fixture marker");}
        require(!g.publish(true) && !g.abandon() && !fs::exists(t.path/finalName) &&
                read(marker)=="unrelated","unexpected child must not be published or deleted");
    }
    {
        Temp t;
        Group none(nullptr);
        require(!none.ready() && !none.publish(true),"invalid root admitted");
        HANDLE a{},b{}; require(CreatePipe(&a,&b,nullptr,0)!=0,"test pipe");
        Handle pipe(a),write(b); Group notDir(pipe.get());
        require(!notDir.ready(),"non-directory root admitted");
        auto pinned=pinFixtureRoot(t.path);
        require(fs::create_directory(t.path/stagingName),"existing staging directory");
        Group occupied(pinned.get());
        require(!occupied.ready() && fs::is_directory(t.path/stagingName),"existing stage was opened");
    }
    {
        Temp t;
        const auto target=t.path/L"other", alias=t.path/L"alias", existing=t.path/finalName;
        require(fs::create_directory(target),"reparse fixture directory");
        constexpr DWORD symlinkFlags=SYMBOLIC_LINK_FLAG_DIRECTORY | 2u;
        if(CreateSymbolicLinkW(alias.c_str(),target.c_str(),symlinkFlags)) {
            auto aliasPin=pinFixtureRoot(alias); Group refused(aliasPin.get());
            require(aliasPin && !refused.ready() && fs::is_empty(target),"reparse root was treated as a plain directory");
            require(CreateSymbolicLinkW(existing.c_str(),target.c_str(),symlinkFlags)!=0,"late reparse fixture");
            auto plainPin=pinFixtureRoot(t.path); Group g(plainPin.get());
            require(g.stage(rawBytes,wetBytes) && !g.publish(true) && g.abandon() &&
                    fs::is_symlink(existing) && fs::is_empty(target),"reparse final followed or changed");
            std::cout<<"PASS real reparse root and final entry refused on this NTFS runner\n";
        } else {
            const auto error=GetLastError();
            require(error==ERROR_PRIVILEGE_NOT_HELD || error==ERROR_ACCESS_DENIED ||
                    error==ERROR_INVALID_PARAMETER,"unexpected reparse fixture setup error");
            std::cout<<"SKIP real reparse fixture: Windows symlink creation unavailable ("<<error<<")\n";
        }
    }
    std::cout<<"PASS fixed-NTFS no-replace group rename, exact mono/stereo PCM24, collision/revocation/failure and no public half take\n";
}
}
int main() try {run();return 0;}
catch(const std::exception& ex){std::cerr<<"FAIL "<<ex.what()<<'\n';return 1;}
