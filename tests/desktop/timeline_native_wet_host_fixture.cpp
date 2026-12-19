// SPDX-License-Identifier: MIT
// C++20 -I. -Icore/dsp/include; isolated private Linux or APFS fixture only.
#include "apps/desktop/timeline_native_wet_host.hpp"
#include <cstdlib>
#include <fstream>
#include <iostream>
#if defined(__APPLE__)
#include <sys/attr.h>
#endif

#if (defined(__linux__) && defined(SYS_renameat2) && defined(O_PATH)) || \
    (defined(__APPLE__) && defined(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES) && \
     defined(IOPOL_MATERIALIZE_DATALESS_FILES_OFF) && defined(SF_DATALESS) && defined(O_NOFOLLOW_ANY))
namespace h=voxgleam::desktop::timeline_native_wet_host;
namespace w=h::w;
namespace n=h::n;
namespace g=h::g;
namespace r=h::r;
namespace t=voxgleam::timeline;
namespace c=n::nc::catalog;
namespace fs=std::filesystem;
constexpr unsigned countA=129,countB=161;
#ifdef VG_WRAP_PREAD
static bool watch{};
static unsigned rawReads{},wetReads{};
extern "C" ssize_t __real_pread(int,void*,std::size_t,off_t);
extern "C" ssize_t __wrap_pread(int handle,void* out,std::size_t bytes,off_t offset) {
    struct stat s{};
    if(watch && ::fstat(handle,&s)==0) {
        if(s.st_size==44+3*countA+1 || s.st_size==44+3*countB+1)++rawReads;
        if(s.st_size==44+6*countA || s.st_size==44+6*countB)++wetReads;
    }
    return __real_pread(handle,out,bytes,offset);
}
#endif
namespace {
using Bytes=std::vector<std::uint8_t>;
using n::fd::Fd;
unsigned checks{};
void expect(bool ok,const char* why) {
    ++checks;if(!ok){std::cerr<<"FAIL native timeline Wet: "<<why<<'\n';std::exit(1);}
}
r::Key key(std::uint64_t value){return n::detail::key(value,value*19);}
r::Key uuid(int directory) {
#if defined(__APPLE__)
    struct attrlist attrs{};
    attrs.bitmapcount=ATTR_BIT_MAP_COUNT;attrs.volattr=ATTR_VOL_INFO|ATTR_VOL_UUID;
    std::array<std::uint8_t,sizeof(std::uint32_t)+16> buffer{};
    expect(::fgetattrlist(directory,&attrs,buffer.data(),buffer.size(),0)==0,"exact APFS volume UUID");
    std::uint32_t extent{};std::memcpy(&extent,buffer.data(),sizeof(extent));
    expect(extent==buffer.size(),"volume identity length");
    r::Key out{};std::copy_n(buffer.begin()+sizeof(extent),out.size(),out.begin());
    expect(r::detail::nonzero(out),"nonzero local volume identity");return out;
#else
    (void)directory;return key(991); // fixture volume certificate; native object identity is measured
#endif
}
Fd dir(int parent,const char* part) {
    Fd d(::openat(parent,part,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC));
    struct stat observed{};
    expect(d && n::fd::privateDirectory(d.get(),observed),"disposable private directory");
    return d;
}
void create(int folder,const char* name,std::span<const std::uint8_t> bytes) {
    Fd output(::openat(folder,name,O_CREAT|O_EXCL|O_WRONLY|O_NOFOLLOW|O_CLOEXEC,0600));
    expect(output && n::nc::detail::writeAll(output.get(),bytes) &&
           n::nc::detail::sync(output.get()) && output.close(),"write only fresh fixture leaf");
}
Bytes bytes(const fs::path& file) {
    std::ifstream input(file,std::ios::binary);return {std::istreambuf_iterator<char>(input),{}};
}
Bytes wav(unsigned channels,unsigned frames,unsigned seed) {
    const auto n=frames*channels*3;
    const auto head=voxgleam::recording::pcm24::header(48000,channels,n);
    Bytes result(44+n+(n&1),0);
    std::copy(head.begin(),head.end(),result.begin());
    for(std::size_t i=0;i<n;++i)result[44+i]=static_cast<std::uint8_t>(i*41+seed*29+channels);
    if(channels==2) {
        const std::array<std::uint8_t,6> endpoints{0,0,0x80,0xff,0xff,0x7f};
        std::copy(endpoints.begin(),endpoints.end(),result.begin()+44+6*5);
    }
    return result;
}
r::Digest digest(std::span<const std::uint8_t> payload) {
    voxgleam::recording::recovery::Sha256 hash;
    hash.update({reinterpret_cast<const char*>(payload.data()),payload.size()});
    const auto parsed=r::decodeWriterDigest(hash.digest());expect(bool(parsed),"payload digest");return *parsed;
}
g::Object identity(int parent,const char* name,const r::Key& volume) {
    Fd held(name?::openat(parent,name,O_RDONLY|O_CLOEXEC|O_NOFOLLOW):-1);
    const auto fd=name?held.get():parent;
    struct stat exact{};
    expect(::fstat(fd,&exact)==0,"observe exact fixture inode");
    const auto i=n::detail::identify(fd,exact,volume);
    expect(bool(i),"observe stable native identity");return *i;
}
struct Take {
    Fd exact;
    fs::path path;
    Bytes raw,wet;
    r::Encoded receipt;
    r::Key volume;
    r::Fields sealed;
    g::Scope scope;
    g::Id handoff{},observation{};
};
Take source(const fs::path& root,int parent,const char* name,
            const n::nc::Store& store,r::Key project,unsigned frames,unsigned id,g::Id owner) {
    expect(::mkdirat(parent,name,0700)==0,"fresh synthetic group");
    auto exact=dir(parent,name);
    const auto volume=uuid(exact.get());
    auto raw=wav(1,frames,id),wet=wav(2,frames,id);
    const r::Fields sealed{project,key(id),id*3,48000,800+id,frames,
        digest(std::span(raw).subspan(44,frames*3)),digest(std::span(wet).subspan(44,frames*6))};
    const auto receipt=r::encode(sealed);expect(bool(receipt),"writer receipt");
    create(exact.get(),"raw.wav",raw);create(exact.get(),"wet.wav",wet);create(exact.get(),"pair.receipt",*receipt);
    const g::Objects originals{identity(exact.get(),nullptr,volume),identity(exact.get(),"raw.wav",volume),
                               identity(exact.get(),"wet.wav",volume)};
    const auto stored=c::registerNew({sealed,originals},[&](auto address,const auto& row){return store.insertNew(address,row);});
    expect(stored==c::Write::stored,"independent original pair registration");
    return {std::move(exact),root/name,std::move(raw),std::move(wet),*receipt,volume,sealed,
            {project,owner,100u+id,11u+id},50u+id,70u+id};
}
}
int main(int argc,char** argv) {
    if(argc!=2 || !fs::is_empty(argv[1]))return 2;
    const auto root=fs::canonical(argv[1]);
    const auto parent=dir(AT_FDCWD,root.c_str());
    expect(::mkdirat(parent.get(),"private-catalog",0700)==0,"isolated native catalog");
    const auto catalog=dir(parent.get(),"private-catalog");
    auto pinned=n::nc::Store::pinAppPrivateDirectory(catalog.get());
    expect(bool(pinned),"pin independent source registry");
    const auto store=std::make_shared<const n::nc::Store>(std::move(*pinned));
    constexpr unsigned owner=901;
    const auto project=key(12);
    const auto a=source(root,parent.get(),"native-a",*store,project,countA,21,owner);
    const auto b=source(root,parent.get(),"native-b",*store,project,countB,22,owner);
    bool allowA=true,allowB=true;
    const auto acquire=[&](const Take& s,const bool& still,w::Id id,w::Id leaseId,g::Id observation) {
        const auto active=[&s,&still](const g::Scope& scope,g::Id handoff) {
            return still && scope==s.scope && handoff==s.handoff;
        };
        auto p=n::verifyChosen({s.scope,s.handoff,s.exact.get(),s.volume,true},*store,s.observation,active);
        if(!p)return h::Lease::Handle{};
        return h::Lease::adopt(std::move(*p),store,observation,id,leaseId,active);
    };
    expect(!acquire(a,allowA,1,601,a.observation+1),"cannot adopt from wrong verified observation");
    const auto leaseA=acquire(a,allowA,1,601,a.observation),leaseB=acquire(b,allowB,2,602,b.observation);
    expect(leaseA && leaseB && leaseA->seal()==a.sealed && leaseA->identity().stamp.firstFrame==a.sealed.firstFrame &&
           leaseB->projectBinding().key==b.sealed.take,"native authority contributes stable binding and exact geometry");
    const auto stampA=leaseA->identity().stamp,stampB=leaseB->identity().stamp;
    const std::array stamps{stampA,stampB};
    const std::array clips{t::Clip{8,stampA,{2,10},100},t::Clip{9,stampB,{5,13},110}};
    auto editor=t::Editor::create(48000,clips,stamps);
    expect(editor && editor->split(1,8,104,stamps)==t::Status::ok &&
           editor->trim(2,10,{105,107},stamps)==t::Status::ok,"revisioned project split and trim");
    const w::Window wanted{{project,7,3,22},owner,1002,{103,115}};
    h::Active state{wanted,&*editor,{leaseA,leaseB}};
    const auto observe=[&]{return state;};
#ifdef VG_WRAP_PREAD
    watch=true;
#endif
    const auto output=h::preview(wanted,observe);
    expect(output.status==w::Status::ready&&output.rendered.frames==12&&output.rendered.startFrame==103&&
           h::current(output.authority,observe),"native two-take preview");
#ifdef VG_WRAP_PREAD
    expect(rawReads==0 && wetReads==3,"exact three selected Wet reads, no reread of RAW");
    const auto priorReads=wetReads;
    const auto changedAfterRead=[&]{
        auto active=state;if(wetReads>priorReads)++active.window.selection;return active;
    };
    const auto missed=h::preview(wanted,changedAfterRead);
    expect(missed.status!=w::Status::ready && missed.rendered.wav.empty() &&
           wetReads==priorReads+1 && rawReads==0,"window change after native PCM read drops buffer and stops further reads");
#endif
    Bytes expected;
    const auto head=voxgleam::recording::pcm24::header(48000,2,12*6);
    expected.insert(expected.end(),head.begin(),head.end());
    const auto frame=[&](const Take& s,unsigned src){
        expected.insert(expected.end(),s.wet.begin()+44+6*src,s.wet.begin()+44+6*(src+1));
    };
    const auto gap=[&](unsigned n){expected.insert(expected.end(),n*6,0);};
    frame(a,5);gap(1);frame(a,7);frame(a,8);gap(3);for(unsigned i=5;i<10;++i)frame(b,i);
    expect(std::ranges::equal(expected,output.rendered.wav,[](auto u,auto v){return u==std::uint8_t(v);}),
           "exact original signed stereo samples at clipped ranges with true silence");

    auto wrong=wanted;++wrong.owner;
    expect(h::preview(wrong,observe).status==w::Status::staleEdit,"stale workspace");
    wrong=wanted;wrong.editor.project=key(13);
    expect(h::preview(wrong,observe).status==w::Status::staleEdit,"wrong active project cannot read");
    allowB=false;
    expect(h::preview(wanted,observe).status==w::Status::unavailableSource &&
           !h::current(output.authority,observe),"revoked native lease cannot render/adopt");allowB=true;

    const w::ExportChoice requested{wanted,{11,12,root/"selection.wav",true}};
    const auto approval=[&]{return h::ExportActive{requested,state};};
    expect(h::saveSelection({requested,false},approval).result.status==w::io::SaveStatus::cancelled,
           "preview does not authorize native publication");
    expect(h::saveSelection({requested,true},approval).result.status==w::io::SaveStatus::saved &&
           bytes(requested.destination.path)==expected,"explicit export re-reads exact native samples");
    expect(h::saveSelection({requested,true},approval).result.status==w::io::SaveStatus::alreadyExists &&
           bytes(requested.destination.path)==expected,"no overwrite of existing export");
    auto original=requested;original.destination.path=a.path/"wet.wav";
    expect(h::saveSelection({original,true},[&]{return h::ExportActive{original,state};}).result.status==
           w::io::SaveStatus::alreadyExists && bytes(a.path/"wet.wav")==a.wet,"original selected WAV cannot be clobbered");

    auto canceled=requested;canceled.destination.path=root/"retired.wav";
    bool staging=false;
    const auto late=[&]{
        auto result=canceled;
        for(const auto& entry:fs::directory_iterator(root))
            if(entry.path().filename().native().starts_with(".voxgleam-pending-")) {
                staging=true;++result.destination.folderIdentity;break;
            }
        return h::ExportActive{result,state};
    };
    expect(h::saveSelection({canceled,true},late).result.status==w::io::SaveStatus::stale &&
           staging && !fs::exists(canceled.destination.path),"latest exact chooser rejects stage and discards it");
    expect(bytes(a.path/"raw.wav")==a.raw && bytes(b.path/"raw.wav")==b.raw &&
           bytes(a.path/"wet.wav")==a.wet && bytes(b.path/"wet.wav")==b.wet &&
           bytes(a.path/"pair.receipt")==Bytes(a.receipt.begin(),a.receipt.end()) &&
           bytes(b.path/"pair.receipt")==Bytes(b.receipt.begin(),b.receipt.end()) &&
           std::distance(fs::directory_iterator(root),fs::directory_iterator{})==4,
           "all original source bytes and pair receipts untouched, stage cleaned");
#ifdef VG_WRAP_PREAD
    watch=false;
#endif
    expect(::renameat(b.exact.get(),"wet.wav",b.exact.get(),"old-wet.wav")==0,"remove synthetic exact old object");
    create(b.exact.get(),"wet.wav",b.wet);
    expect(h::preview(wanted,observe).status==w::Status::unavailableSource &&
           !h::current(output.authority,observe),"native same-content replacement is not the pinned Wet object");
    expect(bytes(b.path/"wet.wav")==b.wet && bytes(b.path/"old-wet.wav")==b.wet,
           "adapter made no changes to either fixture object");
    std::cout<<"PASS "<<checks<<" native multi-take host checks\n";
}
#else
int main(){return 77;}
#endif
