#include "core/recording/windows_raw_stage.hpp"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <random>
#include <stdexcept>

namespace {
namespace st=voxgleam::recording::windows_raw_stage;
namespace fs=std::filesystem;
void require(bool yes,const char* what) {
    if(!yes) throw std::runtime_error(what);
}
struct Temp {
    fs::path path;
    Temp() {
        const auto root=fs::canonical(fs::temp_directory_path());
        for(unsigned i=0;i<10;++i) {
            auto next=root/("vg-raw-stage-"+std::to_string(std::random_device{}()));
            if(fs::create_directory(next)) {path=std::move(next);return;}
        }
        throw std::runtime_error("could not create private fixture directory");
    }
    ~Temp(){if(!path.empty()){std::error_code why;fs::remove_all(path,why);}}
};
st::detail::Handle pinForFixtureOnly(const fs::path& dir) {
    return st::detail::Handle(CreateFileW(dir.c_str(),FILE_READ_ATTRIBUTES|FILE_LIST_DIRECTORY|
            FILE_ADD_FILE|FILE_TRAVERSE|SYNCHRONIZE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
            nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
}
std::size_t names(const fs::path& dir) {
    return std::distance(fs::directory_iterator(dir),fs::directory_iterator{});
}
std::string read(const fs::path& p) {
    std::ifstream f(p,std::ios::binary);
    require(f.is_open(),"could not read fixture result");
    return {std::istreambuf_iterator<char>(f),std::istreambuf_iterator<char>()};
}
void writeFile(const fs::path& p,std::string_view value) {
    std::ofstream f(p,std::ios::binary);
    f.write(value.data(),static_cast<std::streamsize>(value.size()));
    f.close();
    require(bool(f),"could not create fixture marker");
}
constexpr char pristine[]={
    'R','I','F','F', 36,0,0,0, 'W','A','V','E', 'f','m','t',' ', 16,0,0,0,
    1,0,1,0, static_cast<char>(0x80),static_cast<char>(0xbb),0,0,
    static_cast<char>(0x80),0x32,2,0, 3,0,24,0, 'd','a','t','a',0,0,0,0
};
constexpr char data[]{0x12,0x34,0x56,0}; // one fake signed PCM24 sample and RIFF pad
void fill(st::StagedFile& file) {
    auto corrected=std::to_array(pristine);
    corrected[4]=40;
    corrected[40]=3;
    require(file.append(pristine) && file.append(data) && file.rewritePrefix(corrected),"write or patch failed");
}
void verify(const fs::path& raw) {
    auto expected=std::string(pristine,sizeof(pristine)) + std::string(data,sizeof(data));
    expected[4]=40; expected[40]=3;
    require(read(raw)==expected,"published WAV bytes were not exactly preserved");
}
void requireSaved(st::StagedFile& stage) {
    const auto outcome=stage.publish();
    if(outcome!=st::Publish::saved)
        throw std::runtime_error("root-relative Nt rename refused, NTSTATUS "+std::to_string(stage.lastRenameStatus()));
}

void run() {
    Temp temp;
    const auto testOpt=st::OptIn::isolatedFixedNtfs;
    const auto sample=temp.path/"sample";
    require(fs::create_directory(sample),"fixture directory");
    auto dir=pinForFixtureOnly(sample);
    require(bool(dir) && !st::detail::FixtureRawHandleAccess::open(dir.get()) && names(sample)==0,"default created content");
    require(!st::detail::FixtureRawHandleAccess::open(nullptr,testOpt) && !st::detail::FixtureRawHandleAccess::open(INVALID_HANDLE_VALUE,testOpt) &&
            !st::detail::guidRootLength(L"\\\\?\\UNC\\example\\share\\file") &&
            !st::detail::guidRootLength(L"\\\\?\\Volume{bad}\\none"),"unverified or remote-shaped input");
    {
        HANDLE a{},b{};
        require(CreatePipe(&a,&b,nullptr,0)!=0,"synthetic pipe creation");
        st::detail::Handle in(a),out(b);
        require(!st::detail::FixtureRawHandleAccess::open(in.get(),testOpt),"non-disk handle admitted");
    }
    {
        auto stage=st::detail::FixtureRawHandleAccess::open(dir.get(),testOpt);
        require(bool(stage),"could not create staged file on local fixed NTFS");
        dir.reset(); // file object owns an independent exact directory reference
        fill(*stage);
        require(!fs::exists(sample/"raw.wav") && names(sample)==1,"premature public WAV");
        requireSaved(*stage);
        require(stage->publish()==st::Publish::failed && stage->abandon() && names(sample)==1,
                "repeat publish or abandon touched the committed file");
        verify(sample/"raw.wav");
    }
    auto another=pinForFixtureOnly(sample);
    require(bool(another),"collision fixture pin");
    {
        auto stage=st::detail::FixtureRawHandleAccess::open(another.get(),testOpt);
        require(bool(stage),"cannot create collision stage");
        fill(*stage);
        require(stage->publish()==st::Publish::exists && stage->abandon() && names(sample)==1,
                "existing final was not refused or private stage lingered");
        verify(sample/"raw.wav");
    }
    {
        const auto unsuccessful=temp.path/"abort";
        require(fs::create_directory(unsuccessful),"abort fixture");
        const auto handle=pinForFixtureOnly(unsuccessful);
        auto stage=st::detail::FixtureRawHandleAccess::open(handle.get(),testOpt);
        require(bool(stage) && stage->append(data),"abort fixture stage");
        require(!stage->rewritePrefix(pristine) && stage->publish()==st::Publish::failed &&
                stage->abandon() && names(unsuccessful)==0,"failed stage was published or not abandoned");
        auto dropped=st::detail::FixtureRawHandleAccess::open(handle.get(),testOpt);
        require(bool(dropped) && dropped->append(data),"destructor fixture stage");
        dropped.reset();
        require(names(unsuccessful)==0,"staging destructor left a name in ordinary abort");
    }
    {
        const auto original=temp.path/"before", moved=temp.path/"moved";
        const auto take=original/"take";
        require(fs::create_directories(take),"identity fixture parent");
        auto originalHandle=pinForFixtureOnly(take);
        require(bool(originalHandle),"fixture old exact handle");
        const auto expectedVeto=[](DWORD error) {return error==ERROR_ACCESS_DENIED || error==ERROR_SHARING_VIOLATION;};
        const bool ancestorMoved=MoveFileExW(original.c_str(),moved.c_str(),0)!=0;
        if(!ancestorMoved) {
            const auto error=GetLastError();
            require(expectedVeto(error) && fs::is_directory(take) && !fs::exists(moved),
                    "ancestor move failed for other reason or changed the selected tree");
            std::puts("OBSERVED OS sharing/permission veto: an ancestor with a held descendant did not move");
            require(fs::create_directory(moved),"direct rename fixture parent");
        }
        const auto relocated=moved/"take";
        bool exactMoved=ancestorMoved;
        if(!exactMoved) {
            exactMoved=MoveFileExW(take.c_str(),relocated.c_str(),0)!=0;
            if(!exactMoved) {
                const auto error=GetLastError();
                require(expectedVeto(error) && fs::is_directory(take) && !fs::exists(relocated),
                        "held-directory move failed for other reason or changed either tree");
            }
        }
        const auto real=exactMoved?relocated:take;
        const auto substitute=exactMoved?take:relocated;
        require(fs::create_directories(substitute),"second directory");
        writeFile(substitute/"raw.wav","untouched-substitute");
        auto stage=st::detail::FixtureRawHandleAccess::open(originalHandle.get(),testOpt);
        require(bool(stage),"held directory could not stage");
        originalHandle.reset();
        fill(*stage);
        require(names(real)==1 && names(substitute)==1,"stage used wrong directory");
        requireSaved(*stage);
        require(read(substitute/"raw.wav")=="untouched-substitute" && names(substitute)==1 &&
                names(real)==1,"held-file publish targeted substitute");
        verify(real/"raw.wav");
        if(ancestorMoved) std::puts("PASS after native ancestor rename and old-path substitute: held object received raw.wav");
        else if(exactMoved) std::puts("PASS after native held-directory rename and old-path substitute: held object received raw.wav");
        else std::puts("PASS native move veto (no rename-away evidence): held object and second directory remained distinct");
    }
    std::puts("PASS native fixed NTFS: no-clobber raw.wav, exact staged WAV bytes, handle-only abort, held-directory publication does not use a substitute, default-off");
}
}
int main() try {run();return 0;}
catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
