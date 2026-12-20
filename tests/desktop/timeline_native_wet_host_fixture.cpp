// SPDX-License-Identifier: MIT
// C++20 -I. -Icore/dsp/include; isolated private Linux or APFS fixture only.
#include "apps/desktop/timeline_native_wet_host.hpp"
#if defined(VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW) && VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW
#include "apps/desktop/timeline_selected_pair_session.hpp"
#if defined(VG_TEST_MOUNTED_TIMELINE_PREVIEW)
#include "apps/timeline-audition-preview/visit.hpp"
#include "apps/timeline-audition-preview/visibility_fence.hpp"
#endif
#endif
#include <chrono>
#include <cstdlib>
#if defined(__APPLE__) || defined(__linux__)
#include <sys/resource.h>
#endif
#include <fstream>
#include <iostream>
#include <string_view>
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
struct IoCounts {
    bool active{};
    struct stat raw[2]{},wet[2]{},catalog{};
    std::uint64_t rawCalls{},wetCalls{},wetBytes{},maxWetBytes{},catalogSyncs{};
    std::chrono::steady_clock::duration syncTime{};
};
static IoCounts continuousIo;
static bool watch{};
static unsigned rawReads{},wetReads{};
extern "C" ssize_t __real_pread(int,void*,std::size_t,off_t);
extern "C" ssize_t __wrap_pread(int handle,void* out,std::size_t bytes,off_t offset) {
    struct stat s{};
    if(watch && ::fstat(handle,&s)==0) {
        if(s.st_size==44+3*countA+1 || s.st_size==44+3*countB+1)++rawReads;
        if(s.st_size==44+6*countA || s.st_size==44+6*countB)++wetReads;
    }
    const auto got=__real_pread(handle,out,bytes,offset);
    if(continuousIo.active && ::fstat(handle,&s)==0) {
        for(const auto& raw:continuousIo.raw)if(n::fd::same(s,raw))++continuousIo.rawCalls;
        for(const auto& wet:continuousIo.wet)if(n::fd::same(s,wet)) {
            ++continuousIo.wetCalls;
            if(got>0) {
                continuousIo.wetBytes+=got;
                continuousIo.maxWetBytes=std::max(continuousIo.maxWetBytes,static_cast<std::uint64_t>(got));
            }
        }
    }
    return got;
}
#ifdef VG_WRAP_FSYNC
extern "C" int __real_fsync(int);
extern "C" int __wrap_fsync(int handle) {
    struct stat s{};
    if(!continuousIo.active || ::fstat(handle,&s)!=0 || !n::fd::same(s,continuousIo.catalog))
        return __real_fsync(handle);
    const auto begin=std::chrono::steady_clock::now();
    const auto rc=__real_fsync(handle);
    continuousIo.syncTime+=std::chrono::steady_clock::now()-begin;
    ++continuousIo.catalogSyncs;
    return rc;
}
#endif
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
#if defined(VG_TEST_MOUNTED_TIMELINE_PREVIEW)
namespace v=voxgleam::desktop::timeline_audition_preview;
struct Backend {
    unsigned started{},closed{};
    bool allowClose{true};
    v::mac::Acquire acquire;
    v::mac::Cookie exact;
    std::shared_ptr<const v::mac::ProcessPermit> permit;
    [[nodiscard]] bool begin(const v::mac::Selected& output,const v::mac::Cookie& cookie) {
        expect(!exact && output.endpoint.uid=="synthetic.stereo.output","mount uses one explicit exact endpoint");
        permit=acquire(output,cookie);expect(bool(permit) && permit->current(output,cookie),"actual shared process-slot grant");
        exact=cookie;++started;return true;
    }
    [[nodiscard]] bool drain(const v::mac::Selected&,const v::mac::Cookie& cookie) {
        if(!exact)return true;
        expect(exact==cookie && !cookie->maySubmit(),"drain receives only the originally fenced callback");
        ++closed;
        if(!allowClose)return false;
        exact.reset();permit.reset();return true;
    }
    [[nodiscard]] bool occupied()const noexcept{return bool(exact);}
};

// Separate opt-in case: unlike the sparse, long-timeline checks below, every
// selected frame comes from a full, independently registered source. Neither
// fixture generation nor its reference comparison needs a whole-file buffer.
struct ContinuousTake { Fd folder; fs::path path; r::Fields seal; r::Key volume; };
ContinuousTake continuousTake(int parent,const fs::path& root,const char* name,const n::nc::Store& store,
                              r::Key project,unsigned id,unsigned frames) {
    expect(::mkdirat(parent,name,0700)==0,"fresh continuous synthetic take");
    auto folder=dir(parent,name);
    const auto volume=uuid(folder.get());
    const auto lane=[&](unsigned channels) {
        Fd fd(::openat(folder.get(),channels==1?"raw.wav":"wet.wav",
                       O_CREAT|O_EXCL|O_WRONLY|O_NOFOLLOW|O_CLOEXEC,0600));
        const unsigned dataSize=frames*3*channels;
        const auto header=voxgleam::recording::pcm24::header(48000,channels,dataSize);
        expect(fd && n::nc::detail::writeAll(fd.get(),{reinterpret_cast<const std::uint8_t*>(header.data()),header.size()}),
               "fresh PCM24 header");
        voxgleam::recording::recovery::Sha256 hash;
        std::array<std::uint8_t,4096*6> buffer;
        for(unsigned f=0;f<frames;) {
            const auto count=std::min(4096u,frames-f);
            const auto data=std::span(buffer).first(count*3*channels);
            for(unsigned i=0;i<count;++i)for(unsigned ch=0;ch<channels;++ch) {
                // Dense, source-specific signed PCM: distinct channels, no zero samples.
                const auto magnitude=1u+(((f+i)*65537u+id*3607u+channels*79u+ch*157u)&0x3fffffu);
                const auto sample=ch ? (0u-magnitude) : magnitude;
                for(unsigned k=0;k<3;++k)data[(i*channels+ch)*3+k]=std::uint8_t(sample>>(k*8));
            }
            hash.update({reinterpret_cast<const char*>(data.data()),data.size()});
            expect(n::nc::detail::writeAll(fd.get(),data),"write bounded synthetic source block");
            f+=count;
        }
        std::array<std::uint8_t,1> pad{};
        expect(!(dataSize&1) || n::nc::detail::writeAll(fd.get(),pad),"mono odd-byte pad");
        expect(n::nc::detail::sync(fd.get()) && fd.close(),"finish only fresh fixture source");
        const auto result=r::decodeWriterDigest(hash.digest());
        expect(bool(result),"complete source-payload digest");return *result;
    };
    const r::Fields seal{project,key(id),id*3,48000,800+id,frames,lane(1),lane(2)};
    const auto receipt=r::encode(seal);expect(bool(receipt),"full-length synthetic pair receipt");
    create(folder.get(),"pair.receipt",*receipt);
    const g::Objects exact{identity(folder.get(),nullptr,volume),identity(folder.get(),"raw.wav",volume),
                           identity(folder.get(),"wet.wav",volume)};
    expect(c::registerNew({seal,exact},[&](auto addr,const auto& row){return store.insertNew(addr,row);})
           ==c::Write::stored,"independent native full-length registration");
    return {std::move(folder),root/name,seal,volume};
}

int continuous(const fs::path& root) {
    namespace session=voxgleam::desktop::timeline_selected_pair_session;
    using Host=session::Owner;
    constexpr unsigned rate=48000, nA=90*rate+17, nB=91*rate+37, frames=nA+nB;
    constexpr unsigned fromA=7,fromB=13, timelineStart=73;
    const auto parent=dir(AT_FDCWD,root.c_str());
    expect(::mkdirat(parent.get(),"continuous-registry",0700)==0,"new app-private test registry");
    const auto cat=dir(parent.get(),"continuous-registry");auto pinned=n::nc::Store::pinAppPrivateDirectory(cat.get());
    expect(bool(pinned),"pin exact synthetic catalog");
    const auto store=std::make_shared<const n::nc::Store>(std::move(*pinned));
    const auto project=key(92);
    const auto a=continuousTake(parent.get(),root,"take-a",*store,project,51,nA+fromA+5);
    const auto b=continuousTake(parent.get(),root,"take-b",*store,project,52,nB+fromB+9);
    const auto host=std::make_shared<Host>(project,902);
    const auto verifyAndInstall=[&](const ContinuousTake& src,unsigned chooser,Host::Install expected) {
        const auto scope=host->scope(chooser);expect(bool(scope),"current owner chooser");
        const auto live=[&](const g::Scope& s,g::Id handoff){return s==*scope && handoff==chooser && host->scope(chooser)==scope;};
        auto prepared=n::verifyChosen({*scope,chooser,src.folder.get(),src.volume,true},*store,scope->catalog,live);
        std::stop_source gesture;
        expect(prepared && host->installNative(*scope,std::move(*prepared),store,gesture.get_token())==expected,
               "complete RAW and Wet hashes and exact source objects confirmed");
    };
    verifyAndInstall(a,1,Host::Install::accepted);verifyAndInstall(b,2,Host::Install::accepted);
    const auto stamp=[](unsigned i,const r::Fields& s){return t::SourceStamp{i,s.incarnation,s.rate,s.firstFrame,s.frames};};
    const std::array stamps{stamp(1,a.seal),stamp(2,b.seal)};
    const std::array clips{
        t::Clip{1,stamps[1],{fromB,fromB+nB},timelineStart},
        t::Clip{2,stamps[0],{fromA,fromA+nA},timelineStart+nB}
    };
    auto editor=t::Editor::create(rate,clips,stamps);
    expect(editor && host->adopt(host->snapshot().view,std::move(*editor)),"two trimmed continuous clips in B/A order");
    unsigned scans=0;const auto backend=std::make_shared<Backend>();
    const auto visit=v::Visit<Backend>::make(1,[&]{return host->auditionProject();},Host::auditionMedia(host),
        [&](auto){++scans;return v::graph::ep::Snapshot{};},[&](auto permit){backend->acquire=std::move(permit);return backend;});
    expect(visit && visit->enter(),"silent mounted visit");
    const auto displayed=visit->project();
    const w::Range range{timelineStart,timelineStart+frames};
    expect(displayed.extent==range && !visit->chooseRange({displayed,range,1}),"long editor range is not auditionable");
    const auto ticket=visit->beginExport(displayed,range);expect(bool(ticket),"real separate explicit export");
    const auto destination=root/"continuous.wav";
    const auto picked=v::wet_export::Picked::pin(ticket->window.selection,destination,true,ticket->stop);
    expect(bool(picked),"pin new exact output");const auto writer=Host::wetExport(host);
#ifdef VG_WRAP_PREAD
    const auto observeMedia=[&](const ContinuousTake& source,unsigned i){
        expect(::fstatat(source.folder.get(),"raw.wav",&continuousIo.raw[i],AT_SYMLINK_NOFOLLOW)==0 &&
               ::fstatat(source.folder.get(),"wet.wav",&continuousIo.wet[i],AT_SYMLINK_NOFOLLOW)==0,
               "identify selected media for read counts");
    };
    observeMedia(a,0);observeMedia(b,1);
    expect(::fstat(cat.get(),&continuousIo.catalog)==0,"identify independent catalog for sync counts");
    continuousIo.active=true;
#endif
    const auto begin=std::chrono::steady_clock::now();
    const auto saved=visit->saveWet(*ticket,writer,picked);
    const auto elapsed=std::chrono::duration<double>(std::chrono::steady_clock::now()-begin).count();
#ifdef VG_WRAP_PREAD
    continuousIo.active=false;
    expect(continuousIo.rawCalls==0 && continuousIo.wetCalls>1 && continuousIo.wetBytes==frames*6ull &&
           continuousIo.maxWetBytes<=6*n::maxWetReadFrames,"bounded exact physical Wet reads and no RAW rereads");
    std::cout<<"saveWet IO: raw_preads="<<continuousIo.rawCalls<<" wet_preads="<<continuousIo.wetCalls
             <<" max_wet_read_bytes="<<continuousIo.maxWetBytes;
#ifdef VG_WRAP_FSYNC
    std::cout<<" catalog_fsyncs="<<continuousIo.catalogSyncs<<" catalog_fsync_seconds="
             <<std::chrono::duration<double>(continuousIo.syncTime).count();
#endif
    std::cout<<'\n';
#endif
    expect(saved.result.status==v::wet_export::S::saved && saved.result.file &&
           saved.result.file->frames==frames && saved.result.file->startFrame==timelineStart &&
           !scans && !backend->started && !backend->closed,"genuine export with no device operations");
    std::ifstream out(destination,std::ios::binary);
    std::array<char,44> actual{};out.read(actual.data(),actual.size());
    expect(out && actual==voxgleam::recording::pcm24::header(rate,2,frames*6),"exact geometry and PCM24 WAV header");
    const auto compare=[&](const ContinuousTake& original,unsigned offset,unsigned count){
        std::ifstream src(original.path/"wet.wav",std::ios::binary);src.seekg(44+offset*6);
        std::array<char,6144*6> reference,render;
        while(count) {
            const auto n=std::min(count,6144u);
            src.read(reference.data(),6*n);out.read(render.data(),6*n);
            expect(src && out && std::equal(reference.begin(),reference.begin()+6*n,render.begin()),
                   "every output sample matches independently read trimmed Wet");
            count-=n;
        }
    };
    compare(b,fromB,nB);compare(a,fromA,nA);
    expect(out.peek()==std::char_traits<char>::eof() && out.eof() && !out.bad() && fs::file_size(destination)==44+6ull*frames,
           "exact stereo extent, including partial final chunk; no trailing data");
    verifyAndInstall(a,3,Host::Install::duplicate);verifyAndInstall(b,4,Host::Install::duplicate);
    rusage usage{};expect(::getrusage(RUSAGE_SELF,&usage)==0,"read process maximum RSS");
#if defined(__APPLE__)
    const auto peakKiB=usage.ru_maxrss/1024;
#else
    const auto peakKiB=usage.ru_maxrss;
#endif
    std::cout<<"PASS continuous registered Wet: frames="<<frames<<" pcm_bytes="<<frames*6
             <<" save_seconds="<<elapsed<<" process_peak_rss_KiB="<<peakKiB<<" scans=0 opens=0\n";
    return 0;
}
#endif

}
int main(int argc,char** argv) {
#if defined(VG_TEST_MOUNTED_TIMELINE_PREVIEW) && defined(VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW) && VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW
    if(argc==3 && std::string_view(argv[1])=="--continuous" && fs::is_directory(argv[2]) && fs::is_empty(argv[2]))
        return continuous(fs::canonical(argv[2]));
#endif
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
    // Real registered leases in a long edited timeline: preview is still
    // capped, but an explicit file export retains the distant end clip.
    constexpr t::Frame last=48000ull*180+1;
    const std::array farClips{t::Clip{1,stampA,{2,4},0},t::Clip{2,stampB,{5,7},last-2}};
    auto farEditor=t::Editor::create(48000,farClips,stamps);
    expect(bool(farEditor),"long native linked take edit");
    const w::Window farWindow{{project,9,1,23},owner,1005,{0,last}};
    h::Active farState{farWindow,&*farEditor,{leaseA,leaseB}};
    const w::ExportChoice farChoice{farWindow,{14,12,root/"long-selection.wav",true}};
    expect(h::preview(farWindow,[&]{return farState;}).status==w::Status::invalidExtent,
           "long export does not expand preview cap");
    const auto farResult=h::saveSelection({farChoice,true},[&]{return h::ExportActive{farChoice,farState};});
    expect(farResult.result.status==w::io::SaveStatus::saved && fs::file_size(farChoice.destination.path)==44+last*6,
           "two verified native sources, one long edit WAV");
    {
        std::ifstream in(farChoice.destination.path,std::ios::binary);
        std::array<std::uint8_t,12> first{},end{};
        in.seekg(44);in.read(reinterpret_cast<char*>(first.data()),12);
        in.seekg(44+(last-2)*6);in.read(reinterpret_cast<char*>(end.data()),12);
        expect(in && std::equal(first.begin(),first.end(),a.wet.begin()+44+2*6) &&
               std::equal(end.begin(),end.end(),b.wet.begin()+44+5*6),
               "first and last stereo samples match original registered Wet pair B beyond 180s");
    }
#ifdef VG_WRAP_PREAD
    watch=false;
#endif
#if defined(VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW) && VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW
    // Same real native chooser verification/typed adoption used by the
    // dedicated Workbench profile. No fake source authority or device.
    namespace session=voxgleam::desktop::timeline_selected_pair_session;
    using Host=session::Owner;
    const auto host=std::make_shared<Host>(project,902);
    const auto install=[&](const Take& source,w::Id chooser,std::stop_token stop={},bool cancelAfterVerify=false) {
        const auto scope=host->scope(chooser);
        expect(bool(scope),"real owner supplied exact chooser scope");
        const auto current=[&](const g::Scope& expected,g::Id handoff){
            return expected==*scope && handoff==scope->chooser && host->scope(chooser)==scope;
        };
        auto verified=n::verifyChosen({*scope,scope->chooser,source.exact.get(),source.volume,true},*store,scope->catalog,current);
        expect(bool(verified),"real owner prepared exact independently registered pair");
        std::stop_source late;
        if(cancelAfterVerify)late.request_stop();
        if(cancelAfterVerify || !stop.stop_possible())stop=late.get_token();
        return host->installNative(*scope,std::move(*verified),store,stop);
    };
    std::stop_source chooserA,chooserB;
    expect(install(a,100,{},true)==Host::Install::cancelled && !host->snapshot().confirmed,
           "cancellation after verification cannot publish a native grant");
    expect(install(a,101,chooserA.get_token())==Host::Install::accepted &&
           host->newFromOnlySource(),"real Workbench seeds the first exact source");
    chooserA.request_stop();
    const auto media=Host::auditionMedia(host);
    auto windowA=w::Window{host->snapshot().view,902,1,{3,9}};
    const auto announceA=[&]{return std::optional{windowA};};
    const auto first=media.render(windowA,announceA,{});
    const auto grantedA=media.prove(first.authority,announceA,{});
    expect(first.status==w::Status::ready && grantedA && grantedA->size()==1 &&
           !grantedA->front().lifetime.stop_requested(),"transient chooser does not retire the first approved lease");
    expect(install(b,102,chooserB.get_token())==Host::Install::accepted &&
           !grantedA->front().lifetime.stop_requested() && !media.prove(first.authority,announceA,{}),
           "second select preserves the first source token but invalidates old project generation");
    chooserB.request_stop();
    const t::SourceStamp sa{1,a.sealed.incarnation,a.sealed.rate,a.sealed.firstFrame,a.sealed.frames};
    const t::SourceStamp sb{2,b.sealed.incarnation,b.sealed.rate,b.sealed.firstFrame,b.sealed.frames};
    const std::array nativeStamps{sa,sb};
    const std::array nativeClips{t::Clip{1,sa,{4,9},100},t::Clip{2,sb,{5,10},110}};
    auto actual=t::Editor::create(48000,nativeClips,nativeStamps);
    expect(actual && host->adopt(host->snapshot().view,std::move(*actual)),"real Workbench adopts this multi-clip Editor");
    const auto projection=host->auditionProject();
    expect(projection.owner==902 && projection.rate==48000 && projection.extent==w::Range{100,115},
           "worker and screen see canonical absolute project bounds including silence");
    const w::Window chosen{projection.view,projection.owner,2,{102,113}};
    const auto announce=[&]{return std::optional{chosen};};
    const auto rendered=media.render(chosen,announce,{});
    const auto proof=media.prove(rendered.authority,announce,{});
    expect(rendered.status==w::Status::ready && rendered.rendered.startFrame==102 && rendered.rendered.frames==11 &&
           proof && proof->size()==2 && proof->at(0).lifetime==grantedA->front().lifetime,
           "both true native sources render through real locked Editor; leases not fabricated from files/selection");
    const auto exact=std::span(rendered.rendered.wav).subspan(44);
    const auto equal=[](auto bytes,auto raw){return std::ranges::equal(bytes,raw,[](auto a,auto b){
        return std::uint8_t(a)==std::uint8_t(b);});};
    expect(equal(exact.first(3*6),std::span(a.wet).subspan(44+6*6,3*6)) &&
           std::ranges::all_of(exact.subspan(3*6,5*6),[](auto b){return b==0;}) &&
           equal(exact.last(3*6),std::span(b.wet).subspan(44+5*6,3*6)),"exact stereo samples and gap survive the real owner");
    expect(install(b,103)==Host::Install::duplicate &&
           !proof->at(0).lifetime.stop_requested() && proof->at(1).lifetime.stop_requested(),
           "same-source explicit reselection revokes exactly B before new source is visible");
    auto newer=chosen;newer.editor=host->snapshot().view;++newer.selection;
    const auto announceNew=[&]{return std::optional{newer};};
    const auto refreshed=media.render(newer,announceNew,{});
    const auto proofNew=media.prove(refreshed.authority,announceNew,{});
    expect(proofNew && proofNew->at(1).exact.stamp==proof->at(1).exact.stamp &&
           proofNew->at(1).exact.exactLease>proof->at(1).exact.exactLease &&
           proofNew->at(1).lifetime!=proof->at(1).lifetime,
           "stable project stamp with never-reused exact native lease and stop");
#if defined(VG_TEST_MOUNTED_TIMELINE_PREVIEW)
    const auto backend=std::make_shared<Backend>();
    unsigned scans{};
    const v::graph::ep::Endpoint speaker{"synthetic.stereo.output",71,"Endpoint A",{},{2,1},
        v::graph::ep::Transport::builtIn,48000};
    const auto visit=v::Visit<Backend>::make(2,[&]{return host->auditionProject();},Host::auditionMedia(host),[&](auto) {
        ++scans;return v::graph::ep::Snapshot{true,{speaker}};
    },[&](auto permit){backend->acquire=std::move(permit);return backend;});
    expect(visit && visit->enter() && !scans && !backend->started,"actual mounted visit remains silent at launch and entry");
    namespace exports=v::wet_export;
    const auto writer=Host::wetExport(host);
    const auto pickExport=[&](const auto& ticket,const fs::path& path) {
        return exports::Picked::pin(ticket.window.selection,path,true,ticket.stop);
    };
    const auto shortProject=visit->project();
    expect(!visit->beginExport(shortProject,{99,113}),"can't export outside the actual editor");
    const auto press=visit->beginExport(shortProject,{102,113});
    expect(press.has_value(),"visible editor permits actual separate Save Wet action");
    std::stop_source withdrawn;
    const auto withdrawnChoice=exports::Picked::pin(99,root/"withdrawn.wav",true,withdrawn.get_token());
    expect(bool(withdrawnChoice),"one local chooser lease before cancellation");
    withdrawn.request_stop();
    exports::Transaction withdrawnTransaction(*withdrawnChoice,[](const exports::Commit& commit){return commit();});
    expect(withdrawnTransaction.begin()==exports::S::cancelled &&
           withdrawnTransaction.publish(withdrawn.get_token())==exports::S::cancelled &&
           !fs::exists(root/"withdrawn.wav"),"revoked exact chooser is cancellation, not invalid folder");
    const auto target=pickExport(*press,root/"edited wet.wav");
    expect(target && !exports::Picked::pin(press->window.selection,root/"missing-leaf.wav",false,press->stop),
           "pin only an explicitly completed new exact chooser");
    const auto exported=visit->saveWet(*press,writer,target);
    const auto exportBytes=bytes(root/"edited wet.wav");
    expect(exported.result.status==exports::S::saved && exported.result.file &&
           exported.result.file->startFrame==102 && exported.result.file->frames==11 &&
           equal(exportBytes,rendered.rendered.wav) && !scans && !backend->started &&
           !visit->owner()->projection().window.selection,
           "no preview selection or audio device needed: real Visit exports exact edited Wet bytes and gap");
    expect(visit->saveWet(*press,writer,target).result.status==exports::S::stale &&
           bytes(root/"edited wet.wav")==exportBytes,"one chooser gesture is one-use");
    const auto collision=visit->beginExport(shortProject,{102,113});
    expect(collision && visit->saveWet(*collision,writer,target).result.status==exports::S::invalidDestination &&
           bytes(root/"edited wet.wav")==exportBytes,"a pinned folder from another exact gesture can't be repurposed");
    const auto noOverwrite=visit->beginExport(shortProject,{102,113});
    expect(noOverwrite && visit->saveWet(*noOverwrite,writer,pickExport(*noOverwrite,root/"edited wet.wav")).result.status
               ==exports::S::alreadyExists && bytes(root/"edited wet.wav")==exportBytes,"different gesture still never overwrites");
    const auto cancel=visit->beginExport(shortProject,{102,113});
    bool atCommit=false;
    const auto stopBeforePublish=[&](auto window,const auto& picked,const auto& live,auto gate,auto stop) {
        return writer(window,picked,live,[&](const exports::Commit& commit) {
            atCommit=true;visit->cancelExport(*cancel);
            return gate(commit);
        },stop);
    };
    expect(cancel && visit->saveWet(*cancel,stopBeforePublish,pickExport(*cancel,root/"cancel.wav")).result.status==
           exports::S::stale && atCommit && !fs::exists(root/"cancel.wav"),"exact cancel after completed staging prevents publication");
    expect(std::ranges::none_of(fs::directory_iterator(root),[](const auto& entry){
        return entry.path().filename().native().starts_with(".voxgleam-native-pending-");
    }),"cancel removes only its private staging directory");
    expect(::mkdirat(parent.get(),"save-directory",0700)==0,"fresh chosen save folder");
    const auto displaced=visit->beginExport(shortProject,{102,113});
    const auto staleFolder=[&](auto window,const auto& picked,const auto& live,auto gate,auto stop) {
        return writer(window,picked,live,[&](const exports::Commit& commit) {
            expect(::renameat(parent.get(),"save-directory",parent.get(),"moved-save-directory")==0 &&
                   ::mkdirat(parent.get(),"save-directory",0700)==0,"fixture swaps exact approved destination");
            return gate(commit);
        },stop);
    };
    expect(displaced && visit->saveWet(*displaced,staleFolder,pickExport(*displaced,root/"save-directory/test.wav"))
          .result.status==exports::S::invalidDestination && fs::is_empty(root/"save-directory") &&
          fs::is_empty(root/"moved-save-directory"),"late replacement cannot receive output or leave abandoned staging");
    const auto exportEdit=visit->beginExport(shortProject,{102,113});
    auto fenceExport=visit->beginMutation();
    expect(exportEdit && fenceExport && exportEdit->stop.stop_requested() &&
           !visit->beginExport(shortProject,{102,113}),"project mutation revokes exactly the outstanding export");
    expect(visit->saveWet(*exportEdit,writer,{}).result.status==exports::S::stale,"old job cannot use mutated scope");
    // Let the short visit's graph fence settle without touching devices.
    fenceExport.reset();
    visit->service();
    constexpr w::Frame longEnd=180ULL*48000+119;
    const std::array longClips{t::Clip{1,sa,{4,9},100},t::Clip{2,sb,{5,10},longEnd}};
    auto longEditor=t::Editor::create(48000,longClips,nativeStamps);
    {
        const auto editing=visit->beginMutation();
        expect(editing && longEditor && host->adopt(shortProject.view,std::move(*longEditor)),"mount long exact editor");
    }
    visit->service();
    const auto longProject=visit->project();
    const auto longPress=visit->beginExport(longProject,{102,longEnd+3});
    expect(longPress && !visit->chooseRange({longProject,{102,longEnd+3},1}) &&
           visit->saveWet(*longPress,writer,pickExport(*longPress,root/"long-edited.wav")).result.status==exports::S::saved,
           "same real entry keeps long export separate from bounded audition");
    const auto longIdx=longEnd-102;
    std::ifstream longFile(root/"long-edited.wav",std::ios::binary);
    std::array<char,18> lastWet{};
    longFile.seekg(static_cast<std::streamoff>(44+6*longIdx));
    longFile.read(lastWet.data(),lastWet.size());
    expect(longFile && equal(lastWet,std::span(b.wet).subspan(44+5*6,3*6)) &&
           fs::file_size(root/"long-edited.wav")==44+6*(longEnd+3-102) && !scans && !backend->started,
           "output contains actual second stereo Wet beyond 180s, no output called");
    auto shortAgain=t::Editor::create(48000,nativeClips,nativeStamps);
    {
        const auto restoring=visit->beginMutation();
        expect(restoring && shortAgain && host->adopt(longProject.view,std::move(*shortAgain)),"restore short fixture project");
    }
    visit->service();
    const auto available=visit->review(v::graph::Review::open);
    expect(available.choices.size()==1 && scans==1 && !backend->started,"explicit output chooser lists only");
    expect(visit->chooseOutput(available.choices[0].key) && !backend->started,"commit exact speaker remains silent");
    const auto active=visit->project();
    expect(visit->chooseRange({active,{102,113},2}) && !backend->started,"actual selected interval remains silent");
    const auto auditionOwner=visit->owner();
    v::audition::a::State ui;
    auto refresh=[&] {
        visit->service();
        if(const auto t=ui.refresh(auditionOwner->projection()))auditionOwner->discard(*t);
    };
    const auto prepare=[&] {
        refresh();
        const auto ticket=ui.begin();expect(bool(ticket),"actual selected range enables Prepare");
        auto wet=auditionOwner->render(*ticket);
        expect(ui.complete(*ticket,wet).stage,"rendered known native PCM through mount");
        auditionOwner->stage(*ticket,std::move(wet));refresh();
    };
    const auto command=[&](auto op) {
        refresh();const auto press=ui.issue(op);expect(bool(press),"mounted explicit gesture");
        return auditionOwner->command(*press);
    };
    prepare();
    expect(!backend->started && command(v::audition::a::Operation::seekBegin) && !backend->started &&
           command(v::audition::a::Operation::play) && backend->started==1,"only Play starts exact fake native output");
    std::array left{9.f},right{9.f};
    expect(backend->exact->render(left,right,48000).committed==1 &&
           left.front()!=right.front() && auditionOwner->projection().window.extent==w::Range{102,113},
           "actual selected stereo PCM reaches synthetic packet");
    expect(command(v::audition::a::Operation::pause) && backend->closed==1 &&
           auditionOwner->projection().playhead==103,"Pause drains exactly and preserves project frame");
    expect(command(v::audition::a::Operation::play) && backend->started==2,"fresh Play resumes same authoritative cursor");
    const auto old=backend->exact;
    auto fence=visit->beginMutation();
    expect(fence && !old->maySubmit(),"Workspace mutation synchronously seals packet before editor touch");
    visit->service();
    expect(!backend->occupied() && !visit->chooseRange({active,{102,113},3}),
           "pending actual Owner mutation cannot resume previous preview");
    const auto pressWhileMutating=ui.issue(v::audition::a::Operation::play);
    expect(!pressWhileMutating || !auditionOwner->command(*pressWhileMutating),"queued old Play cannot enter native under mutation");
    namespace edit=voxgleam::desktop::timeline_clip_edit;
    expect(host->editClips({active.view,edit::Command::trim,1,0,{101,105},active.owner})==t::Status::ok &&
           visit->project().view.revision==active.view.revision+1,
           "actual Owner publishes new Editor revision only while exact mutation guard is held");
    fence.reset();refresh();
    expect(!visit->chooseRange({active,{103,110},4}),"old displayed revision cannot reacquire the route");
    expect(visit->chooseRange({visit->project(),{103,110},5}),"fresh explicit range after actual edit");
    prepare();
    expect(command(v::audition::a::Operation::play) && backend->started==3,"fresh exact Play after edit fencing clears");
    auto activeCallback=backend->exact;
    const auto whilePlaying=visit->beginExport(visit->project(),{103,110});
    expect(whilePlaying && visit->saveWet(*whilePlaying,writer,pickExport(*whilePlaying,root/"busy.wav"))
            .result.status==exports::S::failed && !fs::exists(root/"busy.wav") && activeCallback->maySubmit(),
            "a queued export cannot start or delay Pause while exact output is playing");
    const auto beforeHide=visit->beginExport(visit->project(),{103,110});
    expect(beforeHide.has_value(),"new exact export chooser gesture before hide");
    const auto afterHide=pickExport(*beforeHide,root/"hidden.wav");
    backend->allowClose=false;
    // Same exact preview-parent signal as both the real AppKit observer
    // and the JUCE ancestor watcher. No OS UI, audio or device is touched.
    const auto watchedParent=std::make_shared<v::VisibilityFence>([&]{visit->retire();});
    struct Parent {
        const std::shared_ptr<v::VisibilityFence> visibility;
        bool shown{true};
        void hide(){visibility->willHide();shown=false;}
    } projectWindow{watchedParent},unrelated{std::make_shared<v::VisibilityFence>([]{})};
    unrelated.hide();
    expect(activeCallback->maySubmit(),"hiding another window cannot deny the current preview");
    projectWindow.hide();
    expect(!projectWindow.shown && visit->retired() && !activeCallback->maySubmit() && backend->closed==2,
           "actual preview-parent hide immediately denies packets before native close on worker");
    projectWindow.shown=true;
    expect(!activeCallback->maySubmit() && !visit->enter(),"show cannot revive the retired visit");
    expect(beforeHide->stop.stop_requested() && visit->saveWet(*beforeHide,writer,afterHide)
           .result.status==exports::S::stale && !fs::exists(root/"hidden.wav"),"same hide revokes queued Save Wet gesture");
    visit->service();
    expect(!visit->settled() && backend->closed==3 && backend->occupied(),"negative native close retains exact endpoint and slot");
    visit->service();
    expect(!visit->settled() && backend->closed==3 && backend->started==3,
           "timer service does not retry negative close or reopen");
    backend->allowClose=true;visit->service(true);
    expect(visit->settled() && backend->closed==4 && !backend->occupied() && scans==1,
           "explicit same-cookie release settles; no default, rescan or new route");
#endif
    host->retire();
    expect(proofNew->at(0).lifetime.stop_requested() && proofNew->at(1).lifetime.stop_requested() &&
           !media.prove(refreshed.authority,announceNew,{}) && !host->auditionProject().owner,
           "owner retire synchronously stops both real runtime grants before any worker visit");
    expect(bytes(a.path/"wet.wav")==a.wet && bytes(b.path/"wet.wav")==b.wet,
           "actual owner path has not changed either Wet source");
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
