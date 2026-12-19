// SPDX-License-Identifier: MIT
// No device or framework application; native metadata and disposable WAVs only.
#if !defined(__APPLE__) || !defined(__aarch64__)
#include <iostream>
int main() {
    std::cerr<<"SKIP requires native Darwin arm64 local APFS\n";
    return 77;
}
#else
#include "core/recording/native_paired_take_reader.hpp"
#include <cstddef>
#include <cstring>
#include <iostream>
#include <sys/attr.h>

namespace n=voxgleam::recording::native_paired_take_reader;
namespace fd=n::fd;
namespace c=n::nc::catalog;
namespace g=n::g;
namespace r=n::r;
namespace fs=std::filesystem;
namespace {
unsigned checks;
void check(bool ok,const char* why) {
    if(!ok) {std::cerr<<"FAIL Darwin paired proof: "<<why<<'\n';std::exit(1);}++checks;
}
constexpr unsigned rate=48000;
constexpr auto frames=96'001u;
const auto project=n::detail::key(704,713),take=n::detail::key(1704,1713);
constexpr int readFlags=O_RDONLY|O_NOFOLLOW_ANY|O_CLOEXEC|O_NONBLOCK;
fd::Fd privateDir(int at,const char* name) {
    fd::Fd d(::openat(at,name,readFlags|O_DIRECTORY));
    const auto openError=errno;
    struct stat info{};
    const bool eligible=d && fd::privateDirectory(d.get(),info);
    if(!eligible) {
        if(!d) std::cerr<<"private fixture "<<(at==AT_FDCWD?"root":"child")<<" open errno="<<openError<<'\n';
        else {
            const auto local=fd::local(d.get());
            const auto acl=fd::noExternalAcl(d.get());
            std::cerr<<"private fixture "<<(at==AT_FDCWD?"root":"child")<<" mode="<<std::oct<<(info.st_mode&07777)
                <<std::dec<<" owner="<<(info.st_uid==::geteuid())<<" linked="<<(info.st_nlink>0)
                <<" localAPFS="<<local<<" noExtendedACL="<<acl<<'\n';
        }
    }
    check(eligible,"read private local writable APFS directory (0700, no external ACL)");
    return d;
}
fd::Fd leaf(int at,const char* name) {
    fd::Fd f(::openat(at,name,readFlags));
    struct stat s{};
    check(f && ::fstat(f.get(),&s)==0 && S_ISREG(s.st_mode) && s.st_uid==::geteuid() &&
          s.st_nlink==1 && (s.st_mode&07777)==0600 && !(s.st_flags&SF_DATALESS) &&
          fd::noExternalAcl(f.get()),"open exact private non-dataless test leaf");
    return f;
}

// Apple XNU getattrlist(2): a u32 buffer length, then selected fields in
// declared attribute order; ATTR_VOL_INFO adds no field, ATTR_VOL_UUID a UUID.
r::Key sameFdApfsVolume(int selected) {
    struct statfs mount{};
    check(::fstatfs(selected,&mount)==0 && (mount.f_flags&MNT_LOCAL) &&
          !(mount.f_flags&MNT_RDONLY) && std::strcmp(mount.f_fstypename,"apfs")==0,
          "same-FD filesystem is local writable APFS");
    struct attrlist q{};
    q.bitmapcount=ATTR_BIT_MAP_COUNT;q.volattr=ATTR_VOL_INFO|ATTR_VOL_UUID;
    struct Result {std::uint32_t length{};r::Key uuid{};} got;
    static_assert(sizeof(Result)==20 && offsetof(Result,uuid)==4);
    check(::fgetattrlist(selected,&q,&got,sizeof(got),0)==0 &&
          got.length==sizeof(got) && r::detail::nonzero(got.uuid),
          "same-FD ATTR_VOL_UUID supported and nonzero");
    return got.uuid;
}
g::Object observeBirth(int handle,const r::Key& volume) {
    struct stat s{};
    check(::fstat(handle,&s)==0 && s.st_ino && fd::local(handle),
          "same held APFS inode");
    check(sameFdApfsVolume(handle)==volume,"all held objects on actual same APFS UUID");
    struct attrlist q{};
    q.bitmapcount=ATTR_BIT_MAP_COUNT;q.commonattr=ATTR_CMN_CRTIME;
    std::array<std::byte,4+sizeof(timespec)> packed{};
    std::uint32_t length{};
    timespec time{};
    check(::fgetattrlist(handle,&q,packed.data(),packed.size(),0)==0,"same-FD ATTR_CMN_CRTIME");
    std::memcpy(&length,packed.data(),sizeof(length));
    std::memcpy(&time,packed.data()+sizeof(length),sizeof(time));
    check(length==packed.size() && time.tv_sec>0 && time.tv_nsec>=0 && time.tv_nsec<1'000'000'000 &&
          time.tv_sec==s.st_birthtimespec.tv_sec && time.tv_nsec==s.st_birthtimespec.tv_nsec,
          "APFS creation evidence agrees with fstat birth");
    const auto observed=n::detail::identify(handle,s,volume);
    const auto expected=g::Object{volume,n::detail::key(s.st_ino,0),n::detail::key(time.tv_sec,time.tv_nsec)};
    check(observed && *observed==expected,"verify canonical identity and birth witness");
    return expected;
}
void noMaterializeRoundTrip() {
    constexpr auto policy=IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES;
    constexpr auto scope=IOPOL_SCOPE_THREAD;
    const auto before=::getiopolicy_np(policy,scope);
    check(before>=0,"read caller materialization policy");
    {
        const voxgleam::app::suggestion_file::detail::NoMaterialize guard;
        check(guard.ready && ::getiopolicy_np(policy,scope)==IOPOL_MATERIALIZE_DATALESS_FILES_OFF,
              "native thread materialization policy disabled (no cloud placeholder created)");
    }
    check(::getiopolicy_np(policy,scope)==before,"restore caller thread materialization policy");
}
void create(int parent,const char* name,std::span<const std::uint8_t> bytes) {
    fd::Fd out(::openat(parent,name,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW_ANY|O_CLOEXEC,0600));
    check(out && n::nc::detail::writeAll(out.get(),bytes) && n::nc::detail::sync(out.get()) && out.close(),
          "new bounded synthetic test file");
}
std::vector<std::uint8_t> audio(unsigned channels) {
    const auto n=frames*3*channels;
    const auto header=voxgleam::recording::pcm24::header(rate,channels,n);
    std::vector<std::uint8_t> bytes(44+n+(n&1));
    std::copy(header.begin(),header.end(),bytes.begin());
    for(std::size_t j=0;j<n;++j) bytes[44+j]=static_cast<std::uint8_t>(j*13+channels);
    return bytes;
}
r::Digest pcmHash(const std::vector<std::uint8_t>& audio,unsigned channels) {
    const auto payload=std::span(audio).subspan(44,frames*3*channels);
    voxgleam::recording::recovery::Sha256 digest;
    digest.update({reinterpret_cast<const char*>(payload.data()),payload.size()});
    const auto result=r::decodeWriterDigest(digest.digest());
    check(bool(result),"synthetic payload digest");return *result;
}
void publish(int root) {
    for(const auto name:{"app-catalog","exact","copy"})
        check(::mkdirat(root,name,0700)==0,"new isolated fixture directory");
    const auto independent=privateDir(root,"app-catalog");
    const auto exact=privateDir(root,"exact"),copy=privateDir(root,"copy");
    const auto uuid=sameFdApfsVolume(exact.get());
    const auto store=n::nc::Store::pinAppPrivateDirectory(independent.get());
    check(bool(store),"pin app-only APFS registry");
    const auto raw=audio(1),wet=audio(2);
    const r::Fields sealed{project,take,1,rate,739,frames,pcmHash(raw,1),pcmHash(wet,2)};
    const auto receipt=r::encode(sealed);
    check(bool(receipt),"encoded synthetic claim");
    for(auto group:{exact.get(),copy.get()}) {
        create(group,"pair.receipt",*receipt);create(group,"raw.wav",raw);create(group,"wet.wav",wet);
        check(n::nc::detail::sync(group),"APFS capture group directory fsync");
    }
    const auto a=leaf(exact.get(),"raw.wav"),b=leaf(exact.get(),"wet.wav");
    const g::Objects original{observeBirth(exact.get(),uuid),observeBirth(a.get(),uuid),observeBirth(b.get(),uuid)};
    check(original.raw!=original.wet && original.group!=original.raw,"distinct role objects");
    const auto insert=[&](auto id,const auto& bytes){return store->insertNew(id,bytes);};
    const auto first=c::registerNew({sealed,original},insert);
    if(first!=c::Write::stored)
        std::cerr<<"Darwin directory store status "<<static_cast<int>(first)<<'\n';
    check(first==c::Write::stored && c::registerNew({sealed,original},insert)==c::Write::collision,
          "Apple native no-clobber row and directory fsync supported");
    check(n::nc::detail::sync(root),"APFS test root fsync");
    std::cout<<"PASS Darwin APFS publish: "<<checks<<" checks, independent durable row\n";
}
void reopen(int root) {
    const auto independent=privateDir(root,"app-catalog");
    const auto store=n::nc::Store::pinAppPrivateDirectory(independent.get());
    check(bool(store),"restart opens independent APFS registry");
    const auto exact=privateDir(root,"exact"),copy=privateDir(root,"copy");
    const g::Scope owner{project,900,700,500};
    constexpr auto handoff=710ull, observation=810ull;
    const n::Choice selected{owner,handoff,exact.get(),sameFdApfsVolume(exact.get()),true};
    const auto current=[&](const g::Scope& view,g::Id h){return view==owner && h==handoff;};
    const auto a=leaf(exact.get(),"raw.wav"),b=leaf(exact.get(),"wet.wav");
    const g::Objects now{observeBirth(exact.get(),selected.independentlyObservedVolume),
           observeBirth(a.get(),selected.independentlyObservedVolume),observeBirth(b.get(),selected.independentlyObservedVolume)};
    auto checked=n::verifyChosen(selected,*store,observation,current);
    check(checked && checked->take()==take && checked->selection().objects==now,
          "restart authenticates exact independently selected, registered RAW+Wet");
    auto wrong=selected;wrong.exactDirectory=copy.get();wrong.independentlyObservedVolume=sameFdApfsVolume(copy.get());
    check(!n::verifyChosen(wrong,*store,observation,current),"byte-identical copy with same sidecar rejected");
    unsigned installed=0;
    auto install=[&](const r::Fields& fields){
        check(fields.project==project && fields.take==take && fields.firstFrame==739 &&
              fields.rawPcm==pcmHash(audio(1),1) && fields.wetPcm==pcmHash(audio(2),2),
              "exact ordered checked metadata installed");
        ++installed;
    };
    check(checked->adopt(*store,owner,handoff,observation,current,install)==g::Status::approved &&
          checked->reobserve(*store,owner,handoff,observation,current).has_value() && installed==1,
          "serialized one-off exact proof adoption and retained metadata");
    check(checked->adopt(*store,owner,handoff,observation,current,install)==g::Status::stale && installed==1,
          "cannot adopt twice");
    std::array<std::uint8_t,24> range{};
    const auto exactWet=audio(2);
    check(checked->readWetRange(19,range,*store,owner,handoff,observation,current)==n::WetRead::read &&
          std::equal(range.begin(),range.end(),exactWet.begin()+44+19*6),
          "approved exact APFS Wet range remains packed ordered PCM24");
    range.fill(0xee);
    const auto untouched=range;
    check(checked->readWetRange(frames-1,range,*store,owner,handoff,observation,current)==n::WetRead::invalidRange &&
          range==untouched,"overshoot neither reads nor pads a native range");
    auto stale=n::verifyChosen(selected,*store,observation,current);
    check(stale && stale->adopt(*store,owner,handoff+1,observation,current,install)==g::Status::stale && installed==1,
          "late chooser revocation blocks adoption");
    auto swapped=n::verifyChosen(selected,*store,observation,current);
    check(bool(swapped) && ::renameat(exact.get(),"wet.wav",exact.get(),"prior.wav")==0,"replace after worker proof");
    create(exact.get(),"wet.wav",audio(2));
    check(!swapped->reobserve(*store,owner,handoff,observation,current) &&
          swapped->adopt(*store,owner,handoff,observation,current,install)==g::Status::stale && installed==1 &&
          !n::verifyChosen(selected,*store,observation,current),"same-name/byte APFS replacement never adopted");
    check(checked->readWetRange(19,range,*store,owner,handoff,observation,current)==n::WetRead::stale &&
          range==untouched,"already adopted APFS source cannot expose replacement Wet bytes");
    check(::unlinkat(exact.get(),"wet.wav",0)==0 &&
          ::symlinkat("../copy/wet.wav",exact.get(),"wet.wav")==0 &&
          !n::verifyChosen(selected,*store,observation,current),"symlink cannot impersonate an ordered native lane");
    std::cout<<"PASS Darwin APFS restart: "<<checks<<" checks, exact select/hash, same bytes and stale refusal\n";
}
}

int main(int argc,char** argv) {
    static_assert(n::supported,"Darwin SDK no-materialize or nofollow constants unavailable");
    if(argc!=3) {std::cerr<<"usage: fixture publish|reopen private-test-dir\n";return 2;}
    const auto root=privateDir(AT_FDCWD,argv[2]);
    noMaterializeRoundTrip();
    if(std::string_view(argv[1])=="publish") {
        if(!fs::is_empty(argv[2])) return 2;
        publish(root.get());
    } else if(std::string_view(argv[1])=="reopen") reopen(root.get());
    else return 2;
}
#endif
