#include "core/use_case/vocal_mix_save.hpp"
#include "core/use_case/wav.hpp"
#include <array>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <random>
#include <vector>

#if defined(__APPLE__) || defined(__linux__)
#include <csignal>
#include <sys/resource.h>
#endif

namespace {
namespace mix=voxgleam::app::vocal_mix;
namespace save=mix::save;
namespace fs=std::filesystem;
using save::SaveStatus;
void check(bool ok,const char* why) {
    if(!ok) throw std::runtime_error(why);
}
struct Temp {
    fs::path path;
    Temp() {
        const auto parent=fs::canonical(fs::temp_directory_path());
        std::random_device random;
        for(unsigned tries=0;tries<8;++tries) {
            const auto c=parent/("vg-mix-save-"+std::to_string(random()));
            if(fs::create_directory(c)) {path=c; return;}
        }
        throw std::runtime_error("cannot reserve isolated save fixture");
    }
    ~Temp() {if(!path.empty()) {std::error_code ec;fs::remove_all(path,ec);}}
};

bool noPending(const fs::path& dir) {
    for(const auto& e:fs::directory_iterator(dir))
        if(e.path().filename().string().starts_with(".voxgleam-pending-")) return false;
    return true;
}
void put(const fs::path& path,const char* bytes) {
    std::ofstream f(path,std::ios::binary);
    check(bool(f<<bytes),"fixture write");
}
std::vector<char> read(const fs::path& p) {
    std::ifstream in(p,std::ios::binary);
    check(bool(in),"expected output can be read");
    return {std::istreambuf_iterator<char>(in),{}};
}
void none(const save::Result& r,SaveStatus status,const char* why) {
    check(r.status==status && !r.file,why);
}

#if defined(__APPLE__) || defined(__linux__)
class ShortWrite final {
public:
    ShortWrite() {
        check(::getrlimit(RLIMIT_FSIZE,&limit_)==0 && limit_.rlim_max>=128,"read available size limit");
        signal_=std::signal(SIGXFSZ,SIG_IGN);
        check(signal_!=SIG_ERR,"ignore expected process-local file-size signal");
        auto proposed=limit_;
        proposed.rlim_cur=128;
        check(::setrlimit(RLIMIT_FSIZE,&proposed)==0,"apply deterministic write fault");
    }
    ~ShortWrite() { (void)::setrlimit(RLIMIT_FSIZE,&limit_); std::signal(SIGXFSZ,signal_); }
private:
    struct rlimit limit_{};
    void (*signal_)(int){};
};
#endif
}

int main() try {
    Temp t;
    const std::array<float,3> left{0.f,.25f,-.25f},right{.25f,-.125f,0.f},backing{.125f,.125f,0.f};
    const save::Program scope{41,3,12,{9,4},save::Source{26,8}};
    save::VerifiedProgram chosen{scope,{{48000,left,right},201},
                             mix::Backing{{48000,backing,{}},200},{}};
    const save::Intent intent{{scope,22,t.path/"derived.WAV",true},true};
    unsigned observations{};
    const auto current=[&]{++observations;return intent.approval;};
    const auto offline=mix::render(chosen.vocal,chosen.backing,chosen.attenuation);
    check(offline.status==mix::Status::ready,"P1 fixture produces offline bytes");
    const auto result=save::saveNew(intent,chosen,current);
    check(result.status==SaveStatus::saved && result.file && result.file->path==intent.approval.destination &&
          result.file->program==scope && result.file->sampleRate==48000 && result.file->frames==4 &&
          result.file->startFrame==200 && result.renderStatus==mix::Status::ready && observations==3 &&
          read(result.file->path)==offline.wav && noPending(t.path),"complete atomic Mix file and bound receipt");
    voxgleam::app::detail::WavSource reader(result.file->path);
    check(reader.info.channels==2 && reader.info.bits==24 && reader.info.sampleRate==48000 &&
          reader.decode({0,4},{},0).samples==std::vector<float>({.125f,.125f,.25f,-.25f}) &&
          reader.decode({0,4},{},1).samples==std::vector<float>({.125f,.375f,-.125f,0.f}) &&
          left==std::array<float,3>{0.f,.25f,-.25f} && right==std::array<float,3>{.25f,-.125f,0.f},
          "actual repo WAV reader sees the expected stereo and sources remain unchanged");
    none(save::saveNew(intent,chosen,current),SaveStatus::alreadyExists,"refuse replacement even of identical bytes");

    const auto newIntent=[&](const char* leaf) {
        auto next=intent; next.approval.destination=t.path/leaf; return next;
    };
    const auto untouched=newIntent("untouched.wav");
    auto decline=untouched; decline.explicitSave=false;
    const auto noConsent=[&] {
        throw std::runtime_error("no observation or filesystem before explicit consent");
        return untouched.approval;
    };
    none(save::saveNew(decline,chosen,noConsent),SaveStatus::cancelled,"must click Save");
    auto unpinned=untouched; unpinned.approval.verifiedLocal=false;
    none(save::saveNew(unpinned,chosen,noConsent),SaveStatus::invalidDestination,"need exact trusted local chooser");
    auto relative=untouched; relative.approval.destination="unapproved.wav";
    none(save::saveNew(relative,chosen,noConsent),SaveStatus::invalidDestination,"no relative paths or defaults");
    auto wrongExt=newIntent("derived.txt");
    none(save::saveNew(wrongExt,chosen,noConsent),SaveStatus::invalidDestination,"WAV name only");
    auto alt=newIntent("audio:extras.wav");
    none(save::saveNew(alt,chosen,noConsent),SaveStatus::invalidDestination,"no alternate stream syntax");
    const auto changeSource=[&](auto change) {
        auto input=chosen; change(input);
        none(save::saveNew(untouched,input,noConsent),SaveStatus::stale,"reject changed program/source before any write");
    };
    changeSource([](auto& p){++p.program.id;});
    changeSource([](auto& p){++p.program.revision;});
    changeSource([](auto& p){++p.program.clip;});
    changeSource([](auto& p){++p.program.printedVocal.id;});
    changeSource([](auto& p){++p.program.printedVocal.revision;});
    changeSource([](auto& p){++p.program.backing->revision;});
    changeSource([](auto& p){p.backing.reset();});

    auto stale=untouched.approval; ++stale.chooserRevision;
    none(save::saveNew(untouched,chosen,[&]{return stale;}),SaveStatus::stale,"obsolete chooser");
    stale=untouched.approval; stale.destination=t.path/"different-chooser.wav";
    none(save::saveNew(untouched,chosen,[&]{return stale;}),SaveStatus::stale,"chooser cannot substitute its pathname");
    check(!fs::exists(untouched.approval.destination) && noPending(t.path),"stale/denied paths untouched");

    const auto pendingIntent=newIntent("program-changed.wav");
    observations=0;
    const auto changed=[&] {
        auto x=pendingIntent.approval;
        if(++observations==3) {
            check(!noPending(t.path),"replacement test reaches final preflight after private staging");
            ++x.program.revision;
        }
        return x;
    };
    none(save::saveNew(pendingIntent,chosen,changed),SaveStatus::stale,"reject changed program after write before commit");
    check(observations==3 && !fs::exists(pendingIntent.approval.destination) &&
          noPending(t.path),"discard whole stale staged output");

    for(const auto* leaf:{"raw.wav","wet.wav","backing.wav"}) {
        const auto existing=newIntent(leaf);
        put(existing.approval.destination,"original-audio-test-sentinel");
        none(save::saveNew(existing,chosen,[&]{return existing.approval;}),
             SaveStatus::alreadyExists,"existing input is never re-opened as output");
        const auto source=read(existing.approval.destination);
        check(std::string(source.begin(),source.end())=="original-audio-test-sentinel","original bytes preserved");
    }
    const auto racing=newIntent("late-collision.wav");
    observations=0;
    const auto appears=[&] {
        if(++observations==3) put(racing.approval.destination,"external-winner");
        return racing.approval;
    };
    none(save::saveNew(racing,chosen,appears),SaveStatus::alreadyExists,"atomic leaf no-replace even after final stage");
    const auto winner=read(racing.approval.destination);
    check(std::string(winner.begin(),winner.end())=="external-winner" && observations==3 && noPending(t.path),
          "late winner survives, no overwrite or partial output");

    const auto refusal=newIntent("would-clip.wav");
    const std::array<float,2> loud{.75f,.75f};
    auto despite=chosen;
    despite.vocal={{48000,loud,loud},1};
    despite.backing=mix::Backing{{48000,loud,{}},1};
    const auto clipped=save::saveNew(refusal,despite,[&]{return refusal.approval;});
    none(clipped,SaveStatus::renderRejected,"clipped program cannot be saved");
    check(clipped.renderStatus==mix::Status::wouldClip && clipped.samplePeak==1.5 &&
          !fs::exists(refusal.approval.destination) && noPending(t.path),"no derived WAV for rejected peaks");
    std::stop_source cancel;
    const auto cancelIntent=newIntent("cancelled.wav");
    observations=0;
    const auto cancelled=[&] {
        if(++observations==3) cancel.request_stop();
        return cancelIntent.approval;
    };
    none(save::saveNew(cancelIntent,chosen,cancelled,cancel.get_token()),
         SaveStatus::cancelled,"can cancel after stage but before publication");
    check(!fs::exists(cancelIntent.approval.destination) && noPending(t.path),"cancel removes stages only");

#if defined(__APPLE__) || defined(__linux__)
    const auto linked=newIntent("broken.wav");
    fs::create_symlink("nonexistent-target",linked.approval.destination);
    none(save::saveNew(linked,chosen,[&]{return linked.approval;}),SaveStatus::alreadyExists,
         "broken link is an occupied leaf, not a default target");
    check(fs::is_symlink(linked.approval.destination),"existing symlink not replaced");
    fs::create_directory(t.path/"target");
    fs::create_directory_symlink(t.path/"target",t.path/"alias");
    auto throughAlias=newIntent("unreachable.wav");
    throughAlias.approval.destination=t.path/"alias"/"unreachable.wav";
    none(save::saveNew(throughAlias,chosen,[&]{return throughAlias.approval;}),
         SaveStatus::invalidDestination,"refuse a chooser path with symlinked parents");
    check(fs::is_empty(t.path/"target"),"no derived file written through an alias");

    const auto broken=newIntent("write-fault.wav");
    std::array<float,64> voice{}; voice[5]=.125f;
    auto longProgram=chosen;
    longProgram.vocal={{48000,voice,voice},200};
    save::Result lost;
    {
        ShortWrite shortWrite;
        lost=save::saveNew(broken,longProgram,[&]{return broken.approval;});
    }
    none(lost,SaveStatus::failed,"a real partial write never appears at the approved destination");
    check(!fs::exists(broken.approval.destination) && noPending(t.path),"remove pending partial WAV on real I/O fault");
#endif
    std::cout<<"PASS explicit derived Mix save: verified generation, exact WAV, no replacement, staged failure and cancellation\n";
    return 0;
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
