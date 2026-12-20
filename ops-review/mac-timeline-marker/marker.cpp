// SPDX-License-Identifier: MIT
// Standalone synthetic QA tool, never linked into an application.
#define VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW 1
#include "apps/desktop/timeline_project_bootstrap.hpp"
#include "apps/desktop/reviewed_capture_folder.hpp"
#include "apps/desktop/timeline_selected_pair_session.hpp"
#include "apps/timeline-audition-preview/visit.hpp"
#if defined(__APPLE__)
#define VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION 1
#include "apps/desktop/mac_timeline_project_bootstrap.hpp"
#include <sys/attr.h>
#endif
#include <cmath>
#include <iostream>
#include <numbers>
namespace b=voxgleam::desktop::timeline_project_bootstrap;
namespace v=voxgleam::desktop::timeline_audition_preview;
namespace s=voxgleam::desktop::timeline_selected_pair_session;
namespace n=voxgleam::recording::native_paired_take_reader;
namespace c=n::nc::catalog;
namespace r=n::r;
using Fd=b::fd::Fd;
using Bytes=std::vector<std::uint8_t>;
constexpr unsigned hz=48000, frames=6*hz;
constexpr char app[]="VoxGleam Timeline Preview", take[]="Stereo Marker 48k";
static void need(bool value,const char* message) {
    if(!value)throw std::runtime_error(message);
}
static Fd directory(int parent,const char* leaf) {
    Fd fd(::openat(parent,leaf,b::detail::dirFlags));
    struct stat st{};
    need(fd && b::fd::privateDirectory(fd.get(),st) && b::detail::heldName(parent,leaf,st),"unsafe project or marker directory");
    return fd;
}
static r::Key volume(int fd) {
    r::Key result{};
#ifdef __APPLE__
    struct attrlist attrs{};
    attrs.bitmapcount=ATTR_BIT_MAP_COUNT;attrs.volattr=ATTR_VOL_INFO|ATTR_VOL_UUID;
    std::array<std::uint8_t,sizeof(std::uint32_t)+16> data{};
    need(::fgetattrlist(fd,&attrs,data.data(),data.size(),0)==0,"cannot measure APFS volume");
    std::uint32_t len{};std::memcpy(&len,data.data(),sizeof(len));
    need(len==data.size(),"volume identity length");
    std::copy_n(data.begin()+sizeof(len),16,result.begin());
#else
    (void)fd;result[0]=1; // Linux fixture only; Mac always measures the native volume.
#endif
    need(r::detail::nonzero(result),"empty volume identity");
    return result;
}
static auto nativeId(int fd,const r::Key& vol) {
    struct stat st{};need(::fstat(fd,&st)==0,"stat");
    auto out=n::detail::identify(fd,st,vol);need(out.has_value(),"native object identity");
    return *out;
}
static void createLeaf(int d,const char* name,std::span<const std::uint8_t> data) {
    Fd f(::openat(d,name,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600));
    need(f && n::nc::detail::writeAll(f.get(),data) && n::nc::detail::sync(f.get()) && f.close(),"exclusive write failed");
}
static int sample(unsigned i,unsigned freq) {
    const unsigned phase=i%hz;
    const double ramp=std::min({1.0,phase/480.0,(hz-1-phase)/480.0});
    return int(std::lround(529285.0*ramp*std::sin(2*std::numbers::pi*freq*phase/hz)));
}
static Bytes marker(unsigned channels) {
    const auto header=voxgleam::recording::pcm24::header(hz,channels,frames*channels*3);
    Bytes out(header.begin(),header.end());out.reserve(44+frames*channels*3);
    auto put=[&](int x) {auto u=static_cast<std::uint32_t>(x);for(unsigned k:{0,8,16})out.push_back(static_cast<std::uint8_t>(u>>k));};
    for(unsigned i=0;i<frames;++i) {
        const auto sec=i/hz;
        const auto left=(sec==1 || sec==4)?sample(i,440):0;
        const auto right=(sec==3 || sec==4)?sample(i,660):0;
        if(channels==1)put((left+right)/2);else{put(left);put(right);}
    }
    return out;
}
static r::Digest payload(const Bytes& bytes) {
    voxgleam::recording::recovery::Sha256 hash;
    hash.update({reinterpret_cast<const char*>(bytes.data()+44),bytes.size()-44});
    auto d=r::decodeWriterDigest(hash.digest());need(d.has_value(),"PCM digest");return *d;
}
static void makePair(int root) {
    const auto made=b::runAct(root,b::Action::createNew);
    need(made.status==b::Status::ready && made.project.has_value(),"fresh workspace creation failed");
    need(::mkdirat(root,take,0700)==0,"refusing existing marker");
    auto pair=directory(root,take);
    auto raw=marker(1),wet=marker(2);
    auto tk=b::detail::randomKey();need(tk.has_value(),"take key");
    const r::Fields seal{made.project->key,*tk,1,hz,0,frames,payload(raw),payload(wet)};
    const auto rec=r::encode(seal);need(rec.has_value(),"seal");
    createLeaf(pair.get(),"raw.wav",raw);createLeaf(pair.get(),"wet.wav",wet);createLeaf(pair.get(),"pair.receipt",*rec);
    Fd rawFD(::openat(pair.get(),"raw.wav",O_RDONLY|O_CLOEXEC|O_NOFOLLOW));
    Fd wetFD(::openat(pair.get(),"wet.wav",O_RDONLY|O_CLOEXEC|O_NOFOLLOW));
    const auto vol=volume(pair.get());
    const n::g::Objects originals{nativeId(pair.get(),vol),nativeId(rawFD.get(),vol),nativeId(wetFD.get(),vol)};
    need(n::nc::detail::sync(pair.get()) && n::nc::detail::sync(root),"sync before registration");
    need(c::registerNew({seal,originals},[&](auto addr,const auto& row){return made.project->catalog->insertNew(addr,row);})
        ==c::Write::stored,"independent catalog registration failed");
}
// No audio backend exists here: even an unexpected begin() can only fail.
struct Silent {
    bool attempted{};
    bool begin(const v::mac::Selected&,const v::mac::Cookie&){attempted=true;return false;}
    bool drain(const v::mac::Selected&,const v::mac::Cookie&){return true;}
    bool occupied()const noexcept{return false;}
};
static void verify(int root,bool account,const char* rootLeaf) {
    const auto opened=
#ifdef __APPLE__
        account ? voxgleam::desktop::mac_timeline_project_bootstrap::run(b::Action::openExisting) :
#endif
        b::runAct(root,b::Action::openExisting);
    (void)account;
    need(opened.status==b::Status::ready && opened.project.has_value(),"cold reopen failed");
    const auto& project=*opened.project;
    auto pair=directory(root,take);
    auto host=std::make_shared<s::Owner>(project.key,1);
    auto scope=host->scope(1);need(scope.has_value(),"selection scope");
    auto current=[&](const n::g::Scope& expected,n::g::Id handoff) {
        return expected==*scope && handoff==scope->chooser && host->scope(1)==scope;
    };
    auto path=std::filesystem::current_path()/rootLeaf/take;
    using Folder=::desktop::mac_capture_app::ReviewedCaptureFolder;
    auto picked=Folder::pin(path,scope->chooser,true);
    need(picked.has_value(),"native folder selection refused");
    const int exact=picked.value().borrow(path,scope->chooser).value_or(-1);
    const auto vol=volume(pair.get());
    need(exact>=0 && nativeId(exact,vol)==nativeId(pair.get(),vol),"native chooser handoff changed");
    auto verified=n::verifyChosen({*scope,scope->chooser,exact,vol,true},*project.catalog,scope->catalog,current);
    need(verified.has_value(),"exact pair not in this catalog (copies not accepted)");
    std::stop_source chooser;
    need(host->installNative(*scope,std::move(*verified),project.catalog,chooser.get_token())==s::Owner::Install::accepted &&
         host->newFromOnlySource(),"exact adoption or New from Take failed");
    auto backend=std::make_shared<Silent>();
    const v::graph::ep::Endpoint speaker{"marker-test-only",71,"fake stereo",{},{2,1},v::graph::ep::Transport::builtIn,hz};
    const auto visit=v::Visit<Silent>::make(1,[&]{return host->auditionProject();},s::Owner::auditionMedia(host),
        [&](auto){return v::graph::ep::Snapshot{true,{speaker}};},[&](auto){return backend;});
    need(visit && visit->enter(),"visit entry");
    auto menu=visit->review(v::graph::Review::open);
    need(menu.choices.size()==1 && visit->chooseOutput(menu.choices.front().key),"fake selection");
    need(visit->chooseRange({visit->project(),{0,frames},1}),"marker range");
    const auto owner=visit->owner();
    v::audition::a::State ui;
    visit->service();if(auto stale=ui.refresh(owner->projection()))owner->discard(*stale);
    const auto ticket=ui.begin();need(ticket.has_value(),"prepare unavailable");
    auto rendered=owner->render(*ticket);
    const auto expected=marker(2);
    need(std::ranges::equal(rendered.rendered.wav,expected,[](auto a,auto b) {
        return static_cast<std::uint8_t>(a)==b;
    }),"rendered Wet differs from the expected L/R marker");
    need(ui.complete(*ticket,rendered).stage,"cannot stage marker");
    owner->stage(*ticket,std::move(rendered));
    visit->service();if(auto stale=ui.refresh(owner->projection()))owner->discard(*stale);
    need(ui.issue(v::audition::a::Operation::play).has_value() && !backend->attempted,"prepare unexpectedly started or unavailable");
    visit->retire();visit->service();
    need(visit->settled() && !backend->attempted,"unable to retire silently");
}
int main(int argc,char** argv) try {
    if(argc!=2)throw std::runtime_error("one explicit action required");
    const std::string_view arg=argv[1];
    bool account=false;
    const bool create=arg=="--create-isolated" || arg=="--create-for-disposable-mac-account";
    need(create || arg=="--verify-isolated" || arg=="--verify-disposable-mac-account","unknown operation");
    account=arg=="--create-for-disposable-mac-account" || arg=="--verify-disposable-mac-account";
    Fd parent(::open(".",b::detail::dirFlags));
    struct stat st{};need(parent && ::fstat(parent.get(),&st)==0,"cannot pin working directory");
    if(account) {
#ifdef __APPLE__
        namespace mac=voxgleam::desktop::mac_timeline_project_bootstrap;
        static_assert(std::string_view(app)==mac::detail::appLeaf);
        auto actual=mac::detail::support();struct stat trusted{};
        need(actual && ::fstat(actual.get(),&trusted)==0 && b::fd::same(st,trusted),
             "run only inside the disposable test account's actual Application Support");
#else
        throw std::runtime_error("disposable-account setup is macOS only");
#endif
    } else need(b::fd::privateDirectory(parent.get(),st),"isolated mode needs private local CWD");
    const char* rootLeaf=account?app:"isolated-marker-project";
    if(create)need(::mkdirat(parent.get(),rootLeaf,0700)==0,"refusing existing app directory; nothing replaced");
    auto root=directory(parent.get(),rootLeaf);
    if(create)makePair(root.get());
    verify(root.get(),account,rootLeaf);
    std::cout<<"PASS registered 6 s stereo marker; reopened and prepared without starting audio.\n";
} catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
