#include "core/use_case/suggestion_draft.hpp"
#include "core/use_case/export_choice.hpp"
#include <fstream>
#include <iostream>
#include <numbers>
#include <stdexcept>
#include <string>

namespace {
namespace fs=std::filesystem;
namespace app=voxgleam::app;
namespace detail=app::detail;
namespace review=voxgleam::recommend::suggestion;
using Draft=app::SuggestionDraft;
using voxgleam::dsp::Params;
constexpr auto yes=review::Consent::confirmedLocally;
constexpr auto stopped=review::Transport::stopped;
constexpr auto recording=review::Transport::active;
constexpr auto suggestion=R"({"schemaVersion":1,"params":{"eq[0].hz":2200,"eq[0].db":-3}})";
constexpr auto second=R"({"schemaVersion":1,"params":{"eq[0].db":-1.5}})";

void check(bool ok,const char* why) {
    if (!ok) throw std::runtime_error(why);
}
std::string bytes(const fs::path& p) {
    std::ifstream input(p,std::ios::binary);
    if (!input) throw std::runtime_error("missing fixture file");
    return {std::istreambuf_iterator<char>(input),{}};
}
struct Scratch {
    fs::path path;
    bool keep;
    Scratch(int argc,char** argv) : keep(argc==2) {
        check(argc<=2,"usage: suggestion_draft_test [new-output-directory]");
        if (keep) {
            path=fs::absolute(argv[1]);
            check(fs::create_directory(path),"new output directory required");
            return;
        }
        std::random_device random;
        for (int i=0;i<8;++i) {
            path=fs::absolute(fs::temp_directory_path()/
                ("vg-draft-test-"+std::to_string(random())+"-"+std::to_string(random())));
            if (fs::create_directory(path)) return;
        }
        throw std::runtime_error("cannot create draft test fixture directory");
    }
    ~Scratch() {
        if (!keep) {
            std::error_code er;
            fs::remove_all(path,er);
        }
    }
};
void stereo(const fs::path& path,unsigned rate) {
    auto f=std::ofstream(path,std::ios::binary);
    f.exceptions(std::ios::failbit|std::ios::badbit);
    const auto n=3u*rate*4u;
    f.write("RIFF",4); detail::integer(f,36+n,4); f.write("WAVEfmt ",8);
    detail::integer(f,16,4); detail::integer(f,1,2); detail::integer(f,2,2);
    detail::integer(f,rate,4); detail::integer(f,rate*4,4); detail::integer(f,4,2);
    detail::integer(f,16,2); f.write("data",4); detail::integer(f,n,4);
    for (unsigned i=0;i<rate*3;++i) {
        const double t=2.*std::numbers::pi*double(i)/rate;
        // Left is a distinct 720-Hz distractor, not the selected right lane.
        const auto left=static_cast<std::int16_t>(13000.*std::sin(720*t));
        const auto right=static_cast<std::int16_t>(14000.*std::sin(380*t)+16000.*std::sin(2200*t));
        detail::integer(f,static_cast<std::uint16_t>(left),2);
        detail::integer(f,static_cast<std::uint16_t>(right),2);
    }
    f.close();
}
double tone(const std::vector<float>& input,unsigned rate,unsigned hz) {
    double real=0, imag=0;
    const auto begin=input.size()/4;
    for (std::size_t j=begin;j<input.size();++j) {
        const auto t=2*std::numbers::pi*double(j)*hz/rate;
        real+=input[j]*std::cos(t); imag+=input[j]*std::sin(t);
    }
    return 2*std::hypot(real,imag)/(input.size()-begin);
}
void clean(const fs::path& parent) {
    for (const auto& f:fs::directory_iterator(parent))
        check(!f.path().filename().string().starts_with(".voxgleam-pending-"),"staging leftovers");
}
Draft::Prepared prepare(Draft& draft,const fs::path& dest,std::stop_token stop={}) {
    auto job=draft.authorize(dest,yes);
    check(job.has_value(),"trusted local render was not authorized");
    return Draft::prepare(std::move(*job),stop);
}
review::Ticket apply(review::Review& panel,std::string_view payload) {
    const auto staged=panel.stage(payload);
    check(staged.preview && staged.error==review::Error::ok,"test suggestion rejected");
    check(panel.apply(staged.preview,yes)==review::Error::ok,"explicit draft application failed");
    return staged.preview;
}
void verifyPair(const fs::path& dest,unsigned rate,app::SampleRange range) {
    const auto dry=detail::read_wav(dest/"A.wav"), edited=detail::read_wav(dest/"B.wav");
    check(dry.rate==rate && edited.rate==rate,"sample rate changed");
    check(dry.samples.size()==range.frameCount && edited.samples.size()==range.frameCount,"not exact selected duration");
    const auto ratio=[rate](const auto& samples) { return tone(samples,rate,2200)/tone(samples,rate,380); };
    check(std::abs(20*std::log10(ratio(edited.samples)/ratio(dry.samples))+3.)<.1,"EQ effect not preserved after match");
    check(tone(dry.samples,rate,720)<.004,"left lane leaked or downmixed");
    voxgleam::analysis::Meter m;
    const auto a=m.measure(dry.samples,rate), b=m.measure(edited.samples,rate);
    check(a.truePeakDbtp<=-1 && b.truePeakDbtp<=-1 && std::abs(a.integratedLufs-b.integratedLufs)<=.5,
          "loudness and true-peak verification");
    check(a.truePeakDbtp<-1.25 && a.truePeakDbtp>-5.5,"headroom safe but unnecessary attenuation");
    auto meta=bytes(dest/"levels.json");
    check(meta.find("\"kind\":\"draft-comparison\"")!=std::string::npos &&
          meta.find("\"startFrame\":"+std::to_string(range.startFrame))!=std::string::npos &&
          meta.find("\"draftRevision\":\"3\"")!=std::string::npos,"comparison/revision metadata");
    check(!fs::exists(dest/"selected.wav") && !fs::exists(dest/"reveal.json") &&
          !fs::exists(dest/"preset-clear.json"),"pretended to be reusable export/preset/blind vote");
}

void validPath(const fs::path& base,unsigned rate) {
    fs::create_directory(base);
    const auto in=base/"stereo.wav";
    stereo(in,rate);
    const auto saved=bytes(in);
    const auto rev=app::inspectWav(in).revision;
    const app::SampleRange range{5309,rate*2-71};
    Draft::Selection spec{in,rev,range,1};
    Params initial;
    initial.outputDb=-2;
    Draft draft(spec,initial);
    const auto dest=base/"comparison";
    check(!draft.authorize(dest,yes),"unknown transport authorized render");
    draft.updateTransport(stopped,stopped);
    check(!draft.authorize(dest,review::Consent::none),"missing consent accepted");
    check(!draft.authorize("relative",yes),"relative output silently allowed");
    // Existing selected export is independent of ephemeral draft edits.
    const app::ChoiceExport chosen{in,base/"prior-export",range,1,rev,"dry",{}};
    check(app::exportChoice(chosen).status==app::Status::success,"setup picked export");
    const auto prior=bytes(chosen.output/"selected.wav");
    const auto priorExportMeta=bytes(chosen.output/"export.json");
    fs::create_directory(base/"blind");
    detail::write_wav(base/"blind"/"A.wav",rate,std::vector<float>(rate,.01f));
    detail::save(base/"blind"/"levels.json","prior blind session");
    const auto priorBlind=bytes(base/"blind"/"A.wav");
    review::Review panel(draft.editor());
    check(panel.stage(suggestion).preview && draft.editor().params==initial && !fs::exists(dest),
          "paste mutated draft or published output");
    auto empty=draft.publish(prepare(draft,base/"unchanged"));
    check(empty.outcome.status==app::Status::unsuitable && !empty.receipt &&
          !fs::exists(base/"unchanged"),"unapplied suggestion created fake A/B");
    const auto ticket=apply(panel,suggestion);
    check(draft.editor().params.outputDb==-2 && draft.editor().revision==3,"gain changed, wrong draft version");
    auto work=prepare(draft,dest);
    if (work.outcome().status!=app::Status::success) throw std::runtime_error(work.outcome().message);
    check(!fs::exists(dest),"worker published without owner validation");
    auto ready=draft.publish(std::move(work));
    if (!ready.receipt) throw std::runtime_error(ready.outcome.message);
    check(ready.receipt->revision()==3 && ready.receipt->path()==dest && draft.isCurrent(*ready.receipt),"bound receipt");
    verifyPair(dest,rate,range);
    const auto compareBefore=bytes(dest/"A.wav");
    const auto duplicate=draft.publish(prepare(draft,dest));
    check(duplicate.outcome.status==app::Status::invalid && !duplicate.receipt &&
          bytes(dest/"A.wav")==compareBefore,"comparison overwrite");
    check(!draft.isCurrent(*ready.receipt),"older request installed after supersession");
    const auto mustNotReplace=draft.publish(prepare(draft,base/"blind"));
    check(mustNotReplace.outcome.status==app::Status::invalid &&
          bytes(base/"blind"/"levels.json")=="prior blind session" &&
          bytes(base/"blind"/"A.wav")==priorBlind,"existing blind session overwritten");
    const auto priorDest=draft.publish(prepare(draft,chosen.output));
    check(priorDest.outcome.status==app::Status::invalid && bytes(chosen.output/"selected.wav")==prior &&
          bytes(chosen.output/"export.json")==priorExportMeta,
          "existing export overwritten");
    check(panel.undo(ticket,yes)==review::Error::ok && draft.editor().params==initial,"draft undo");
    check(!draft.isCurrent(*ready.receipt),"undone receipt playable");
    check(bytes(in)==saved && app::inspectWav(in).revision==rev,"source file modified");
    clean(base);
}

void negatives(const fs::path& base) {
    fs::create_directory(base);
    const auto in=base/"in.wav";
    constexpr unsigned rate=48000;
    stereo(in,rate);
    auto old=app::inspectWav(in).revision;
    const Draft::Selection selection{in,old,{2100,rate},1};

    Draft draft(selection);
    draft.updateTransport(stopped,stopped);
    review::Review reviewPanel(draft.editor());
    apply(reviewPanel,suggestion);
    auto notThis=draft.authorize(base/"moved",yes);
    auto pendingJob=std::move(*notThis);
    auto broken=Draft::prepare(std::move(*notThis));
    check(broken.outcome().status==app::Status::invalid,"moved job reused");
    auto staged=Draft::prepare(std::move(pendingJob));
    check(staged.outcome().status==app::Status::success,"could not stage job");
    Draft foreign(selection);
    foreign.updateTransport(stopped,stopped);
    review::Review foreignPanel(foreign.editor());
    apply(foreignPanel,suggestion);
    check(foreign.publish(std::move(staged)).outcome.status==app::Status::invalid &&
          !fs::exists(base/"moved"),"cross-draft publish");
    auto changed=prepare(draft,base/"changed");
    apply(reviewPanel,second);
    check(draft.publish(std::move(changed)).outcome.status==app::Status::invalid &&
          !fs::exists(base/"changed"),"stale parameters published");
    auto suppress=prepare(draft,base/"suppress");
    auto replacement=prepare(draft,base/"replacement");
    check(draft.publish(std::move(suppress)).outcome.status==app::Status::invalid &&
          !fs::exists(base/"suppress"),"older render superseded");
    auto oldResult=draft.publish(std::move(replacement));
    check(oldResult.receipt && draft.isCurrent(*oldResult.receipt),"new render not current");
    draft.updateTransport(recording,stopped);
    check(!draft.isCurrent(*oldResult.receipt) && !draft.authorize(base/"locked",yes),"recording can play or render");
    draft.updateTransport(stopped,stopped);
    auto busy=prepare(draft,base/"busy");
    draft.updateTransport(stopped,recording);
    draft.updateTransport(stopped,stopped);
    check(draft.publish(std::move(busy)).outcome.status==app::Status::invalid &&
          !fs::exists(base/"busy"),"transient stream lock did not revoke grant");
    draft.editor().params.outputDb=1;
    check(!draft.authorize(base/"gain",yes),"out-of-band gain change accepted");
    draft.editor().params.outputDb=0;

    std::stop_source cancel;
    cancel.request_stop();
    auto canceled=prepare(draft,base/"cancel-worker",cancel.get_token());
    check(canceled.outcome().status==app::Status::cancelled &&
          draft.publish(std::move(canceled)).outcome.status==app::Status::cancelled &&
          !fs::exists(base/"cancel-worker"),"worker cancellation");
    auto beforeCommit=prepare(draft,base/"cancel-owner");
    check(draft.publish(std::move(beforeCommit),cancel.get_token()).outcome.status==app::Status::cancelled &&
          !fs::exists(base/"cancel-owner"),"publish cancellation");
    auto abandoned=prepare(draft,base/"abandon");
    draft.cancelAudition();
    check(draft.publish(std::move(abandoned)).outcome.status==app::Status::invalid &&
          !fs::exists(base/"abandon"),"abandoned comparison published");
    auto switched=prepare(draft,base/"stale-source");
    const auto original=bytes(in);
    {
        // Same filename, valid header and byte length; alter one selected
        // sample and advance the observed source revision deterministically.
        std::fstream f(in,std::ios::binary|std::ios::in|std::ios::out);
        f.exceptions(std::ios::failbit|std::ios::badbit);
        f.seekp(static_cast<std::streamoff>(44+2100*4+2));
        auto index=static_cast<std::size_t>(f.tellp());
        f.put(static_cast<char>(original[index]^1));
    }
    fs::last_write_time(in,old.lastWrite+std::chrono::minutes(1));
    check(bytes(in)!=original && fs::file_size(in)==old.fileBytes,"source mutation fixture");
    check(draft.publish(std::move(switched)).outcome.status==app::Status::invalid &&
          !fs::exists(base/"stale-source"),"changed source revision published");
    auto stale=prepare(draft,base/"corrupt");
    check(stale.outcome().status==app::Status::invalid &&
          draft.publish(std::move(stale)).outcome.status==app::Status::invalid &&
          !fs::exists(base/"corrupt"),"cannot read old source revision");
    old=app::inspectWav(in).revision;
    Draft noChannel({in,old,{0,rate},{}});
    noChannel.updateTransport(stopped,stopped);
    review::Review explicitChannel(noChannel.editor());
    apply(explicitChannel,suggestion);
    const auto test=noChannel.publish(prepare(noChannel,base/"missing-channel"));
    check(test.outcome.status==app::Status::invalid && !test.receipt &&
          !fs::exists(base/"missing-channel"),"stereo downmix inferred");
    clean(base);
}
}

int main(int argc,char** argv) try {
    Scratch scratch(argc,argv);
    validPath(scratch.path/"r441",44100);
    validPath(scratch.path/"r480",48000);
    negatives(scratch.path/"reject");
    std::cout<<"PASS draft: explicit approval, exact stereo excerpt, matched 44.1/48k, stale/locked/cancel/overwrite rejected\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr<<"FAIL: "<<e.what()<<'\n';
    return 1;
}
