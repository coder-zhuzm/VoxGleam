// SPDX-License-Identifier: MIT
#include "core/recording/native_paired_take_reader.hpp"
#include <cstdlib>
#include <iostream>

namespace n=voxgleam::recording::native_paired_take_reader;
namespace fd=n::fd;
namespace c=n::nc::catalog;
namespace g=n::g;
namespace r=n::r;
namespace fs=std::filesystem;
constexpr std::uint32_t rate=48000;
constexpr std::uint64_t frames=48000*2+1; // odd RAW pad, multiple streaming reads
#ifdef VG_WRAP_PREAD
static bool watch{};
static std::size_t audioCalls{},rawCalls{},wetCalls{};
static unsigned injectShort{};
static std::size_t shortCalls{};
static off_t maxAudioBlock{};
extern "C" ssize_t __real_pread(int,void*,std::size_t,off_t);
extern "C" ssize_t __wrap_pread(int fd_,void* out,std::size_t bytes,off_t offset) {
    struct stat s{};
    if(watch && ::fstat(fd_,&s)==0 && (s.st_size==44+frames*3+1 || s.st_size==44+frames*6)) {
        ++audioCalls;
        const bool wet=s.st_size==44+frames*6;
        ++(wet?wetCalls:rawCalls);
        maxAudioBlock=std::max(maxAudioBlock,static_cast<off_t>(bytes));
        if(wet && offset>=44 && injectShort) {
            if(++shortCalls==1) return __real_pread(fd_,out,bytes/2,offset);
            if(injectShort==1) return 0;
        }
    }
    return __real_pread(fd_,out,bytes,offset);
}
#endif
namespace {
unsigned checks;
void check(bool ok,const char* reason) {
    if(!ok) {std::cerr<<"FAIL "<<reason<<'\n';std::exit(1);}++checks;
}
const auto project=n::detail::key(61,71),take=n::detail::key(410,618),
           volume=n::detail::key(91,102); // independently injected fixture volume ID
const g::Scope scope{project,901,17,51};
constexpr auto handoff=150ULL, observation=200ULL;
fd::Fd directory(int parent,const char* name) {
    fd::Fd d(::openat(parent,name,O_DIRECTORY|O_RDONLY|O_NOFOLLOW|O_CLOEXEC));
    struct stat info{};
    check(d && fd::privateDirectory(d.get(),info),"private isolated folder");
    return d;
}
template<class Bytes> void create(int folder,const char* name,const Bytes& bytes) {
    fd::Fd f(::openat(folder,name,O_CREAT|O_EXCL|O_WRONLY|O_CLOEXEC|O_NOFOLLOW,0600));
    check(f && n::nc::detail::writeAll(f.get(),bytes) && n::nc::detail::sync(f.get()) && f.close(),"create synthetic local file");
}
r::Digest digest(std::span<const std::uint8_t> input) {
    voxgleam::recording::recovery::Sha256 h;
    h.update({reinterpret_cast<const char*>(input.data()),input.size()});const auto d=r::decodeWriterDigest(h.digest());
    check(bool(d),"calculate known synthetic PCM digest");return *d;
}
std::vector<std::uint8_t> wave(unsigned channels) {
    const auto n=frames*channels*3;
    const auto h=voxgleam::recording::pcm24::header(rate,channels,static_cast<std::uint32_t>(n));
    std::vector<std::uint8_t> all(h.size()+n+(n&1));
    std::copy(h.begin(),h.end(),all.begin());
    for(std::size_t i=0;i<n;++i) all[44+i]=static_cast<std::uint8_t>(i*7+channels);
    return all;
}
g::Object witness(int root,const char* name) {
    fd::Fd d(name?::openat(root,name,O_RDONLY|O_NOFOLLOW|O_CLOEXEC):-1);
    const int handle=name?d.get():root;
    struct stat info{};
    check(::fstat(handle,&info)==0,"fixture writer held exact native object");
    const auto obj=n::detail::identify(handle,info,volume);
    check(bool(obj),"fixture filesystem has nonzero inode and stable birth evidence");
    return *obj;
}
}

int main(int argc,char** argv) {
    if(argc!=2 || !fs::is_empty(argv[1])) return 2;
    const auto root=directory(AT_FDCWD,argv[1]);
    for(const auto leaf:{"app-store","take","copy"}) check(::mkdirat(root.get(),leaf,0700)==0,"synthetic new groups");
    const auto privateCatalog=directory(root.get(),"app-store");
    const auto exact=directory(root.get(),"take");
    const auto copy=directory(root.get(),"copy");
    const auto store=n::nc::Store::pinAppPrivateDirectory(privateCatalog.get());
    check(bool(store),"independent app-private native catalog");
    const auto raw=wave(1),wet=wave(2);
    const r::Fields sealed{project,take,1,rate,715,frames,digest(std::span(raw).subspan(44,frames*3)),
                                                         digest(std::span(wet).subspan(44,frames*6))};
    const auto receipt=r::encode(sealed);check(bool(receipt),"writer sidecar");
    for(auto dir:{exact.get(),copy.get()}) {
        create(dir,"raw.wav",raw);create(dir,"wet.wav",wet);create(dir,"pair.receipt",*receipt);
    }
    const g::Objects original{witness(exact.get(),nullptr),witness(exact.get(),"raw.wav"),witness(exact.get(),"wet.wav")};
    const n::Choice selected{scope,handoff,exact.get(),volume,true};
    auto current=[](const g::Scope& seen,g::Id slot){return seen==scope && slot==handoff;};
#ifdef VG_WRAP_PREAD
    watch=true;
#endif
    check(!n::verifyChosen(selected,*store,observation,current),"sibling metadata never authorizes");
#ifdef VG_WRAP_PREAD
    check(audioCalls==0,"missing catalog causes zero reads from either WAV");
#endif
    check(c::registerNew({sealed,original},[&](auto id,const auto& bytes){return store->insertNew(id,bytes);})==c::Write::stored,
          "independent original pair registered");
    auto another=selected;another.exactDirectory=copy.get();
    check(!n::verifyChosen(another,*store,observation,current),"same-content copied pair with identical sidecar refused");
    auto implicit=selected;implicit.explicitComplete=false;
    check(!n::verifyChosen(implicit,*store,observation,current),"no implicit chooser");
    auto otherVolume=selected;otherVolume.independentlyObservedVolume=n::detail::key(91,103);
    check(!n::verifyChosen(otherVolume,*store,observation,current),"volume does not come from receipt");
    auto alien=selected;alien.scope.project=n::detail::key(73,72);
    check(!n::verifyChosen(alien,*store,observation,[](auto,auto){return true;}),"another current project cannot import");
#ifdef VG_WRAP_PREAD
    check(audioCalls==0,"authority failures and copied audio still make zero media reads");
#endif
    auto ready=n::verifyChosen(selected,*store,observation,current);
    check(ready && ready->take()==take && ready->selection().objects==original,"both exact lanes measured");
#ifdef VG_WRAP_PREAD
    check(audioCalls>8 && maxAudioBlock<=64*1024,"bounded streaming from both exact chosen files");
    audioCalls=0;maxAudioBlock=0;
#endif
    std::array<std::uint8_t,12> packed{};
    packed.fill(0xee);
    const auto untouched=packed;
    using Read=n::WetRead;
    check(ready->readWetRange(0,packed,*store,scope,handoff,observation,current)==Read::stale &&
          packed==untouched,"checksum-verified but unadopted material cannot read Wet range");
    unsigned adopted=0;
    const auto install=[&](const r::Fields& verified){check(verified==sealed,"trusted catalog metadata installed");++adopted;};
    check(ready->adopt(*store,scope,handoff,observation,current,install)==g::Status::approved &&
          ready->reobserve(*store,scope,handoff,observation,current).has_value(),"adopt and later reobserve still-pinned source");
    check(ready->adopt(*store,scope,handoff,observation,current,install)==g::Status::stale &&
          adopted==1,"one-shot adoption");
#ifdef VG_WRAP_PREAD
    check(audioCalls==0,"post-worker observation does not reread PCM");
    std::stop_source stop;
    auto cancelled=n::verifyChosen(selected,*store,observation,[&](const auto& seen,auto slot){
        if(audioCalls>=3) stop.request_stop();
        return current(seen,slot);
    },stop.get_token());
    check(!cancelled && stop.stop_requested() && audioCalls==3,"cancel midstream prevents further reads");
#endif
    const auto readRange=[&](std::uint64_t start,std::span<std::uint8_t> bytes,std::stop_token stop={}){
        return ready->readWetRange(start,bytes,*store,scope,handoff,observation,current,stop);
    };
    check(readRange(0,packed)==Read::read && std::equal(packed.begin(),packed.end(),wet.begin()+44),
          "offset zero is the original Wet payload, not source firstFrame");
    std::array<std::uint8_t,6> end{};
    check(readRange(frames-1,end)==Read::read && std::equal(end.begin(),end.end(),wet.end()-6),
          "last frame exact stereo s24LE");
    std::vector<std::uint8_t> full(n::maxWetReadFrames*6);
    check(readRange(100,full)==Read::read && std::equal(full.begin(),full.end(),wet.begin()+44+600),
          "maximum bounded request returns exact ordered sample bytes");
#ifdef VG_WRAP_PREAD
    rawCalls=wetCalls=audioCalls=0;
    check(readRange(1,packed)==Read::read && rawCalls==0 && wetCalls==1,"range reads only exact Wet lane");
#endif
    packed=untouched;
    check(readRange(frames-1,packed)==Read::invalidRange && readRange(frames,packed)==Read::invalidRange &&
          readRange(std::numeric_limits<std::uint64_t>::max(),packed)==Read::invalidRange &&
          readRange(0,std::span(packed).first(7))==Read::invalidRange &&
          readRange(0,std::span<std::uint8_t>{})==Read::invalidRange && packed==untouched,
          "reject across-end, empty, overflow and partial-frame reads without output");
    full.resize((n::maxWetReadFrames+1)*6,0xee);
    check(readRange(0,full)==Read::invalidRange,"worker range cap remains enforced");
    auto secondStore=n::nc::Store::pinAppPrivateDirectory(privateCatalog.get());
    check(secondStore && ready->readWetRange(0,packed,*secondStore,scope,handoff,observation,current)==Read::stale &&
          ready->readWetRange(0,packed,*store,scope,handoff+1,observation,current)==Read::stale &&
          ready->readWetRange(0,packed,*store,scope,handoff,observation+1,current)==Read::stale &&
          packed==untouched,"wrong Store, handoff, or observation cannot use approved source");
    std::stop_source cancelledRange;cancelledRange.request_stop();
    check(readRange(0,packed,cancelledRange.get_token())==Read::cancelled && packed==untouched,
          "pre-cancel leaves caller buffer unchanged");
    check(ready->readWetRange(0,packed,*store,scope,handoff,observation,[](auto,auto){return false;})==Read::stale &&
          packed==untouched,"revoked owner cannot read exposed samples");
#ifdef VG_WRAP_PREAD
    injectShort=1;shortCalls=0;
    check(readRange(9,packed)==Read::io && shortCalls==2 && packed==untouched,
          "positive short read then premature EOF publishes no bytes");
    injectShort=2;shortCalls=0;
    check(readRange(9,packed)==Read::read && shortCalls==2 &&
          std::equal(packed.begin(),packed.end(),wet.begin()+44+54),"recoverable positive short read completes exactly");
    packed=untouched;shortCalls=0;
    std::stop_source midRange;
    check(ready->readWetRange(9,packed,*store,scope,handoff,observation,[&](auto s,auto h){
        if(shortCalls) midRange.request_stop();
        return current(s,h);
    },midRange.get_token())==Read::cancelled && shortCalls==1 && packed==untouched,
          "cancel between positive short read and completion never copies samples");
    injectShort=0;wetCalls=0;
    bool replaced=false;
    check(ready->readWetRange(0,packed,*store,scope,handoff,observation,[&](auto s,auto h){
        if(wetCalls && !replaced) {
            replaced=true;
            check(::renameat(exact.get(),"wet.wav",exact.get(),"old-wet.wav")==0,
                  "move fixture Wet after range physical read");
            create(exact.get(),"wet.wav",wet);
        }
        return current(s,h);
    })==Read::stale && replaced && packed==untouched,
          "byte-identical replacement after buffered read refused before copying output");
    check(::unlinkat(exact.get(),"wet.wav",0)==0 && ::renameat(exact.get(),"old-wet.wav",exact.get(),"wet.wav")==0,
          "restore original native object for subsequent fixtures");
#endif
    auto outdated=n::verifyChosen(selected,*store,observation,current);
    check(bool(outdated),"second synthetic independent worker proof");
    check(outdated->adopt(*store,scope,handoff,observation+1,current,install)==g::Status::stale &&
          adopted==1,"changed independent row observation rejected");

    // Retire current held name via an authorized temporary mutation in this synthetic directory.
    auto late=n::verifyChosen(selected,*store,observation,current);
    check(bool(late),"worker checked original pair before replacement");
    check(::renameat(exact.get(),"wet.wav",exact.get(),"prior.wav")==0,"move synthetic original");
    create(exact.get(),"wet.wav",wet);
    check(!late->reobserve(*store,scope,handoff,observation,current) &&
          late->adopt(*store,scope,handoff,observation,current,install)==g::Status::stale &&
          !n::verifyChosen(selected,*store,observation,current),"byte-identical replacement rejected late and on reopen");
    check(::unlinkat(exact.get(),"wet.wav",0)==0 && ::renameat(exact.get(),"prior.wav",exact.get(),"wet.wav")==0,
          "restore synthetic original name");
    fd::Fd w(::openat(exact.get(),"wet.wav",O_WRONLY|O_NOFOLLOW|O_CLOEXEC));
    const auto changed=static_cast<std::uint8_t>(wet[44]^127);
    check(w && ::pwrite(w.get(),&changed,1,44)==1 && w.close(),"fixture modifies the same synthetic inode");
    check(!n::verifyChosen(selected,*store,observation,current),"same registered objects and size, modified exact PCM denied");
    check(::unlinkat(exact.get(),"wet.wav",0)==0 && ::symlinkat("../copy/wet.wav",exact.get(),"wet.wav")==0,
          "fixture symlink substitute");
    check(!n::verifyChosen(selected,*store,observation,current),"one chosen group cannot follow link outside it");
    std::cout<<"native paired reader "<<checks<<" checks passed\n";
}
