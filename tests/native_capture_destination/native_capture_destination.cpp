#include "core/recording/native_capture_destination.hpp"
#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>
#include <type_traits>

namespace cap=voxgleam::recording::native_rate_capture;
namespace dst=voxgleam::recording::native_capture_destination;
namespace fs=std::filesystem;
using dst::DirectoryLease;
using dst::OptIn;
using dst::Result;

#define CHECK(x) do { if (!(x)) throw std::runtime_error(std::string(#x)+" at line "+std::to_string(__LINE__)); } while(false)

constexpr cap::Id takeId=33,chooser=54;
constexpr cap::Source source{1,5,6,16000,2,1};
constexpr cap::Observation exact{source,true,true,true};
constexpr OptIn explicitPrivate=OptIn::trustedPrivateDirectory;
constexpr auto drained=cap::Shutdown::streamAndCallbacksClosedAndEventsDrained;
constexpr cap::PublicationProof grant() { return {takeId,chooser,exact,true}; }

#if defined(__APPLE__) || (defined(__linux__) && defined(SYS_renameat2))
struct Tree {
    fs::path path;
    Tree() {
        auto buffer=(fs::temp_directory_path()/"vg-native-destination-XXXXXX").string();
        const auto result=::mkdtemp(buffer.data());
        CHECK(result);
        path=result;
    }
    ~Tree() { std::error_code ec; fs::remove_all(path,ec); }
};
void folder(const fs::path& p,mode_t mode=0700) {
    CHECK(::mkdir(p.c_str(),mode)==0);
}
dst::detail::Fd openFolder(const fs::path& p) {
    return dst::detail::Fd(::open(p.c_str(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC));
}
std::optional<DirectoryLease> pin(const fs::path& p) {
    const auto held=openFolder(p);
    CHECK(held);
    return DirectoryLease::pin({chooser,held.get(),true},explicitPrivate);
}
std::string contents(const fs::path& p) {
    std::ifstream in(p,std::ios::binary);
    CHECK(in.good());
    return {std::istreambuf_iterator<char>(in),std::istreambuf_iterator<char>()};
}
void put(const fs::path& p,std::string_view text) {
    std::ofstream out(p,std::ios::binary);
    out<<text;
    out.close();
    CHECK(out.good());
}
std::size_t entries(const fs::path& p) {
    return static_cast<std::size_t>(std::distance(fs::directory_iterator(p),fs::directory_iterator{}));
}
std::optional<cap::ClosedTake> synthetic(cap::Id review=chooser) {
    constexpr std::array<float,3> notSelected{0.75f,0.66f,0.5f};
    constexpr std::array<float,3> selected{-0.5f,0.125f,0.25f};
    const std::array<cap::Samples,2> inputs{notSelected,selected};
    cap::Writer writer(takeId,review,source,exact,true,true);
    CHECK(writer.push({takeId,source,10,inputs,true,false})==cap::Feed::accepted);
    CHECK(!writer.close({takeId,exact,13,true,cap::Shutdown::unknown}));
    auto closed=writer.close({takeId,exact,13,true,drained});
    CHECK(closed);
    return closed;
}
void checkSaved(const fs::path& p) {
    const auto data=contents(p/cap::filename);
    CHECK(data.size()==54 && data.substr(0,4)=="RIFF" && data.substr(36,4)=="data");
    CHECK(static_cast<unsigned char>(data[24])==0x80 && static_cast<unsigned char>(data[25])==0x3e);
    CHECK(data[22]==1 && data[34]==24 && static_cast<unsigned char>(data[46])==0xc0 &&
          data[49]==0x10 && data[52]==0x20 && data[53]==0);
    struct stat info{};
    CHECK(::stat((p/cap::filename).c_str(),&info)==0 && (info.st_mode&07777)==0600);
    CHECK(entries(p)==1 && !fs::exists(p/"raw.wav"));
}
void selection() {
    Tree tree;
    const auto held=openFolder(tree.path);
    CHECK(held && dst::platformSupported());
    CHECK(!DirectoryLease::pin({chooser,held.get(),true}));
    CHECK(!DirectoryLease::pin({chooser,held.get(),false},explicitPrivate));
    CHECK(!DirectoryLease::pin({0,held.get(),true},explicitPrivate));
    CHECK(!DirectoryLease::pin({chooser,-1,true},explicitPrivate));
    CHECK(fs::is_empty(tree.path));
    const auto ordinary=tree.path/"ordinary";
    put(ordinary,"fixture");
    dst::detail::Fd nonDirectory(::open(ordinary.c_str(),O_RDONLY|O_CLOEXEC));
    CHECK(nonDirectory && !DirectoryLease::pin({chooser,nonDirectory.get(),true},explicitPrivate));
    const auto notPrivate=tree.path/"not-private";
    folder(notPrivate);
    CHECK(::chmod(notPrivate.c_str(),0755)==0 && !pin(notPrivate));
    CHECK(fs::is_empty(notPrivate) && contents(ordinary)=="fixture");
}

void write() {
    Tree tree;
    const auto picked=tree.path/"picked",moved=tree.path/"renamed-by-owner";
    folder(picked);
    auto d=pin(picked); // original descriptor is already closed by the chooser
    CHECK(d);
    fs::rename(picked,moved);
    folder(picked); // independent folder now carries the old display name
    auto preserved=synthetic();
    CHECK(fs::is_empty(picked) && fs::is_empty(moved));
    unsigned checks{};
    CHECK(d->publish(*preserved,[&]{ ++checks; return grant(); })==Result::saved && checks==2);
    CHECK(fs::is_empty(picked));
    checkSaved(moved);
    auto noSecondWrite=synthetic();
    CHECK(d->publish(*noSecondWrite,[]{ return grant(); })==Result::stale);
}
void revocation() {
    Tree tree;
    for (unsigned n=0;n<8;++n) {
        const auto p=tree.path/std::to_string(n);
        folder(p);
        auto ticket=pin(p);
        auto take=synthetic();
        CHECK(ticket && take);
        unsigned checks{};
        const auto rc=ticket->publish(*take,[&] {
            auto proof=grant();
            ++checks;
            if (n==0) ++proof.destinationRevision;
            if (n==1) proof.exactDestinationCurrent=false;
            if (n==2 && checks==2) proof.current.existingSystemPermission=false;
            if (n==3 && checks==2) ++proof.current.source.incarnation;
            if (n==4 && checks==2) ticket->revoke();
            if (n==5 && checks==2) ++proof.destinationRevision;
            if (n==6 && checks==2) throw std::runtime_error("owner disappeared");
            if (n==7 && checks==2) CHECK(::chmod(p.c_str(),0755)==0);
            return proof;
        });
        CHECK(rc==(n==7?Result::unsafe:n==6?Result::failed:Result::stale));
        CHECK(checks==(n<2?1u:2u) && fs::is_empty(p));
        if (n>=1) CHECK(!take->canPublish(grant()));
    }
    auto invalidated=pin(tree.path);
    auto take=synthetic();
    CHECK(invalidated && take);
    invalidated->revoke();
    unsigned called{};
    CHECK(invalidated->publish(*take,[&]{ ++called; return grant(); })==Result::stale && called==0);
    CHECK(!fs::exists(tree.path/cap::filename) && entries(tree.path)==8);
}
void collision() {
    Tree tree;
    const auto first=tree.path/"prior",second=tree.path/"concurrent";
    folder(first); folder(second);
    put(first/cap::filename,"original");
    auto existing=pin(first); auto take=synthetic();
    CHECK(existing && existing->publish(*take,[]{ return grant(); })==Result::exists);
    CHECK(entries(first)==1 && contents(first/cap::filename)=="original");
    auto concurrent=pin(second); auto later=synthetic();
    CHECK(concurrent);
    unsigned checks{};
    CHECK(concurrent->publish(*later,[&]{
        if (++checks==2) put(second/cap::filename,"separate selected take");
        return grant();
    })==Result::exists && checks==2);
    CHECK(entries(second)==1 && contents(second/cap::filename)=="separate selected take");
}
#endif

int main(int argc,char** argv) {
    static_assert(!std::is_default_constructible_v<DirectoryLease>);
    static_assert(!std::is_copy_constructible_v<DirectoryLease>);
    try {
        CHECK(argc==2);
        const std::string_view suite=argv[1];
#if defined(__APPLE__) || (defined(__linux__) && defined(SYS_renameat2))
        if (suite=="selection") selection();
        else if (suite=="write") write();
        else if (suite=="revocation") revocation();
        else if (suite=="collision") collision();
        else CHECK(false);
#else
        CHECK(suite=="unsupported");
        CHECK(!dst::platformSupported());
        CHECK(!DirectoryLease::pin({chooser,3,true},explicitPrivate)); // no fd or disk access
#endif
        std::cout<<"PASS "<<suite<<"\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr<<"FAIL "<<e.what()<<"\n";
        return 1;
    }
}
