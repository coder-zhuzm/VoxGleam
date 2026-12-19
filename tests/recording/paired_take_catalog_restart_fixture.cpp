// SPDX-License-Identifier: MIT
// Linux test-only IO; the product must implement its own trusted native ports.
#include "core/recording/paired_take_catalog.hpp"
#include "core/recording/native_capture_destination.hpp"
#include "core/recording/stem_take.hpp"
#include <cstdlib>
#include <iostream>
#include <linux/stat.h>

namespace c=voxgleam::recording::paired_take_catalog;
namespace g=c::g;
namespace r=c::r;
namespace rec=voxgleam::recording;
namespace fd=rec::native_capture_destination::detail;
namespace fs=std::filesystem;
namespace {
void check(bool condition,const char* msg) {
    if(!condition) {std::cerr<<"FAIL "<<msg<<'\n';std::exit(1);}
}
r::Key key(std::uint64_t a,std::uint64_t b) {
    r::Key k{};
    for(unsigned i=0;i<8;++i) {k[i]=static_cast<std::uint8_t>(a>>(8*i));k[8+i]=static_cast<std::uint8_t>(b>>(8*i));}
    return k;
}
const auto project=key(100,6),take=key(201,7);
constexpr auto rate=48000U;
constexpr auto frames=13U;
constexpr auto ioFlags=O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK;
g::Object object(int handle) {
    struct statx x{};
    check(::statx(handle,"",AT_EMPTY_PATH|AT_NO_AUTOMOUNT,STATX_INO|STATX_BTIME,&x)==0 &&
          (x.stx_mask&(STATX_INO|STATX_BTIME))==(STATX_INO|STATX_BTIME),"test requires native inode and birth witness");
    return {key(std::uint64_t(x.stx_dev_major)+1,x.stx_dev_minor),key(x.stx_ino,0),
        key(static_cast<std::uint64_t>(x.stx_btime.tv_sec),x.stx_btime.tv_nsec)};
}
fd::Fd dirAt(int parent,const char* leaf) {
    fd::Fd d(::openat(parent,leaf,ioFlags|O_DIRECTORY));
    struct stat s{};
    check(d && fd::privateDirectory(d.get(),s),"exact private test directory");
    return d;
}
fd::Fd fileAt(int dir,const char* leaf) {
    fd::Fd d(::openat(dir,leaf,ioFlags));
    struct stat st{};
    check(d && ::fstat(d.get(),&st)==0 && S_ISREG(st.st_mode) && st.st_nlink==1 &&
          (st.st_mode&07777)==0600 && st.st_uid==::geteuid(),"exact private test regular file");
    return d;
}
void writeNew(int folder,const char* leaf,std::span<const std::uint8_t> bytes) {
    fd::Fd w(::openat(folder,leaf,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600));
    check(w && ::write(w.get(),bytes.data(),bytes.size())==static_cast<ssize_t>(bytes.size()) &&
          ::fsync(w.get())==0 && w.close(),"new test-only file");
}
template<std::size_t N>
std::optional<std::array<std::uint8_t,N>> readExact(int handle) {
    std::array<std::uint8_t,N> bytes{};
    if(::pread(handle,bytes.data(),N,0)!=static_cast<ssize_t>(N)) return {};
    char trailing{};
    if(::pread(handle,&trailing,1,N)!=0) return {};
    return bytes;
}
std::string leaf(c::Address a) {
    std::string filename;
    for(auto k:{a.project,a.take})
        for(auto x:k) {filename+="0123456789abcdef"[x>>4];filename+="0123456789abcdef"[x&15];}
    return filename+".test-row";
}
r::Digest digest(std::span<const std::uint8_t> p) {
    rec::recovery::Sha256 h;
    h.update({reinterpret_cast<const char*>(p.data()),p.size()});
    auto d=r::decodeWriterDigest(h.digest());check(bool(d),"fixture SHA");return *d;
}
template<unsigned Channels> auto wav() {
    constexpr unsigned pcmBytes=frames*Channels*3;
    std::array<std::uint8_t,44+pcmBytes+(pcmBytes&1)> audio{};
    const auto h=rec::pcm24::header(rate,Channels,pcmBytes);
    std::copy(h.begin(),h.end(),audio.begin());
    for(unsigned i=0;i<pcmBytes;++i) audio[44+i]=static_cast<std::uint8_t>(7*i+Channels);
    return audio;
}
template<unsigned Channels> g::Lane verifyWav(int handle) {
    constexpr auto pcmBytes=frames*Channels*3;
    const auto h=rec::pcm24::header(rate,Channels,pcmBytes);
    const auto data=readExact<44+pcmBytes+(pcmBytes&1)>(handle);
    check(data && std::equal(h.begin(),h.end(),data->begin(),[](char a,std::uint8_t b){
              return static_cast<std::uint8_t>(a)==b;
          }) && (!(pcmBytes&1) || data->back()==0),"canonical exact WAV header/length/pad");
    return {rate,frames,digest(std::span<const std::uint8_t>(*data).subspan(44,pcmBytes)),Channels};
}
struct Held {
    fd::Fd group,raw,wet;
    Held(int parent,const char* leaf):group(dirAt(parent,leaf)),raw(fileAt(group.get(),"raw.wav")),
          wet(fileAt(group.get(),"wet.wav")){}
    g::Objects objects() const {return {object(group.get()),object(raw.get()),object(wet.get())};}
};

void writeRegistry(int root) {
    for(const auto leafName:{"registry","recorded","identical","other-recording"})
        check(::mkdirat(root,leafName,0700)==0,"new explicit synthetic directories");
    const auto raw=wav<1>();
    const auto wet=wav<2>();
    const r::Fields seal{project,take,1,rate,301,frames,digest(std::span(raw).subspan(44,frames*3)),
         digest(std::span(wet).subspan(44,frames*6))};
    const auto receipt=r::encode(seal);
    check(bool(receipt),"writer-created sidecar");
    auto other=seal;other.take=key(214,9);
    const auto secondReceipt=r::encode(other);
    check(bool(secondReceipt),"second writer-created sidecar");
    for(const auto path:{"recorded","identical","other-recording"}) {
        const auto folder=dirAt(root,path);
        writeNew(folder.get(),"raw.wav",raw);writeNew(folder.get(),"wet.wav",wet);
        writeNew(folder.get(),"pair.receipt",std::string_view(path)=="other-recording"?*secondReceipt:*receipt);
    }
    const Held original(root,"recorded"), another(root,"other-recording");
    const auto registry=dirAt(root,"registry");
    const auto publish=[&](c::Address id,const c::Encoded& row) {
        auto name=leaf(id);
        struct stat existing{};
        if(::fstatat(registry.get(),name.c_str(),&existing,AT_SYMLINK_NOFOLLOW)==0) return c::Write::collision;
        // This isolated fixture is the only writer; production needs an
        // exclusive staged transaction, not direct final write.
        writeNew(registry.get(),name.c_str(),row);
        return ::fsync(registry.get())==0?c::Write::stored:c::Write::syncUnconfirmed;
    };
    check(c::registerNew({seal,original.objects()},publish)==c::Write::stored,"write trusted registration");
    check(c::registerNew({seal,original.objects()},publish)==c::Write::collision,"immutable duplicate refused");
    check(c::registerNew({other,another.objects()},publish)==c::Write::stored,"identical PCM, independent take");
}
void reopenRegistry(int root) {
    const auto registry=dirAt(root,"registry");
    unsigned lookups=0;
    const auto lookup=[&](c::Address id)->std::optional<c::Encoded> {
        ++lookups;
        auto name=leaf(id);
        fd::Fd f(::openat(registry.get(),name.c_str(),ioFlags));
        return f?readExact<c::rowBytes>(f.get()):std::nullopt;
    };
    const g::Scope newOwner{project,2029,1050,4211};
    const auto consume=[&](const char* name, g::Id generation,bool shouldOpen) {
        const Held chosen(root,name);
        const auto pickedReceipt=fileAt(chosen.group.get(),"pair.receipt");
        const auto encoded=readExact<r::encodedBytes>(pickedReceipt.get());
        check(bool(encoded),"exact selected sidecar");
        const auto parsed=r::parse(*encoded);
        check(parsed.claim.has_value(),"parsed claim carries no access");
        g::Selection selection{newOwner,chosen.objects(),generation,true,true,true};
        auto query=[&] {return c::findAfterChoice(newOwner,parsed.claim->fields.take,selection,5041,lookup);};
        auto registered=query();
        check(bool(registered)==shouldOpen,"trusted row must bind this exact selected pair");
        if(!shouldOpen) return;
        auto gate=g::Gate::begin(*parsed.claim,newOwner,{newOwner,registered,selection});
        check(gate && gate->selected(),"receipt/independent catalog/selection agree");
        const g::Verified proof{*gate->selected(),verifyWav<1>(chosen.raw.get()),verifyWav<2>(chosen.wet.get())};
        auto changed=selection;changed.handoff++;
        auto stale=g::Gate::begin(*parsed.claim,newOwner,{newOwner,registered,selection});
        bool installed=false;
        const auto install=[&](const r::Fields& approved){installed=approved==parsed.claim->fields;};
        check(std::move(*stale).finish(proof,[&]{return g::Observed{newOwner,registered,changed};},install)==g::Status::stale &&
              !installed,"wrong current chooser with exact valid WAVs refused");
        check(std::move(*gate).finish(proof,[&]{
            const Held current(root,name);
            auto observedSelection=selection;observedSelection.objects=current.objects();
            return g::Observed{newOwner,query(),observedSelection};
        },install)==g::Status::approved &&
              installed,"restart, explicitly reopened same pair, independently verified PCM and order");
        const auto before=lookups;
        selection.explicitComplete=false;
        check(!query() && lookups==before,"implicit choice cannot query even metadata");
    };
    consume("recorded",10,true);
    consume("identical",11,false);
    consume("other-recording",12,true);
    const Held original(root,"recorded");
    const g::Selection selected{newOwner,original.objects(),13,true,true,true};
    auto noRegistry=[](c::Address)->std::optional<c::Encoded>{return {};};
    check(!c::findAfterChoice(newOwner,take,selected,5041,noRegistry),"sibling alone cannot authorize enrollment");
    check(!c::findAfterChoice(newOwner,key(214,9),selected,5041,lookup),"same PCM different enrolled take refused");
    const auto mismatch=[&](c::Address){return lookup({project,take});};
    check(!c::findAfterChoice(newOwner,key(214,9),selected,5041,mismatch),"misrouted row validated by exact take key");
    auto otherProject=newOwner;otherProject.project=key(165,18);
    auto otherChoice=selected;otherChoice.scope=otherProject;
    check(!c::findAfterChoice(otherProject,take,otherChoice,5041,mismatch),"misrouted row validated by exact project");
    auto corrupted=lookup({project,take});check(bool(corrupted),"load a row for mutation");
    corrupted->back()^=1;
    check(!c::findAfterChoice(newOwner,take,selected,5041,[&](c::Address){return corrupted;}),"corrupted catalog row refused");
    std::cout<<"PASS paired catalog writer process -> restart -> explicit native selected proof, exact/same-content/cross-key/stale/no-registry checks\n";
}
}

int main(int argc,char** argv) {
    if(argc!=3) return 2;
    const auto root=dirAt(AT_FDCWD,argv[2]);
    if(std::string_view(argv[1])=="publish") {
        if(!fs::is_empty(argv[2])) return 2;
        writeRegistry(root.get());
    } else if(std::string_view(argv[1])=="reopen") reopenRegistry(root.get());
    else return 2;
}
