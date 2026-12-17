#include "core/recording/mac_capture_bridge.hpp"
#include <array>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>

namespace m=voxgleam::recording::mac_capture;
namespace r=voxgleam::recording::raw_input;
#if defined(__APPLE__) && defined(VOXGLEAM_BUILD_MAC_RAW_INPUT) && VOXGLEAM_BUILD_MAC_RAW_INPUT
namespace provenance=voxgleam::recording::native_raw_identity;
#endif
using m::ui::Access;
void check(bool value,const char* scenario) { if (!value) throw std::runtime_error(scenario); }

struct Mock final : m::Backend {
    using mChoice=voxgleam::recording::mac_raw::Selected;
    m::endpoints::Snapshot catalog{true,{
        {"internal",10,"Mac microphone",{1,1},{},m::endpoints::Transport::builtIn,48000},
        {"headset",22,"Same name",{1,2},{2,1},m::endpoints::Transport::bluetooth,44100},
        {"usb",31,"Same name",{2},{},m::endpoints::Transport::usb,48000},
        {"speaker",40,"Speaker",{},{2},m::endpoints::Transport::builtIn,48000},
        {"loopback",32,"Virtual",{1},{2},m::endpoints::Transport::virtualDevice,48000},
        {"narrow",33,"Bluetooth voice mode",{1},{2},m::endpoints::Transport::bluetooth,16000},
        {"uid-34",34,"USB high rate",{2},{},m::endpoints::Transport::usb,96000},
        {"unknown",35,"Bluetooth pending",{1},{},m::endpoints::Transport::bluetooth,0},
        {"uid-36",36,"USB two streams",{2},{},m::endpoints::Transport::usb,48000},
        {"codec",37,"USB unsupported format",{2},{},m::endpoints::Transport::usb,48000},
        {"bad-read",38,"USB metadata unavailable",{1},{},m::endpoints::Transport::usb,48000}}};
    bool streamsChanged{},usbFormatLost{};
    unsigned checks{};
    Access permission{Access::notDetermined};
    std::weak_ptr<m::Prompt> reply;
    unsigned prompts{},opens{},aborts{},reads{};
    bool hold{},corruptReceipt{},failOpen{};
    m::Id intent{};
    mChoice choice;
    r::Id epoch{};
    std::optional<Result> receipt;
    r::Take take;
#if defined(__APPLE__) && defined(VOXGLEAM_BUILD_MAC_RAW_INPUT) && VOXGLEAM_BUILD_MAC_RAW_INPUT
    bool offerIdentity{};
    std::shared_ptr<provenance::Writer> writer;
#endif
    std::array<float,4> left{.5f,-.5f,0.f,.5f},right{-.5f,0.f,.5f,-.5f};
    Access access() noexcept override { return permission; }
    bool request(std::weak_ptr<m::Prompt> finish) noexcept override {
        if (permission!=Access::notDetermined) return false;
        ++prompts; reply=std::move(finish); return true;
    }
    m::endpoints::Snapshot readInputs() noexcept override { ++reads; return catalog; }
    bool supported(const mChoice& input) noexcept override {
        return inspectInput(input)==m::InputStatus::selectable;
    }
    m::InputStatus inspectInput(const mChoice& input) noexcept override {
        ++checks;
        using Status=m::InputStatus;
        switch (input.input.input) {
            case 31: return usbFormatLost?Status::format:Status::selectable;
            case 36: return streamsChanged?Status::selectable:Status::streamLayout;
            case 37: return Status::format;
            case 38: return Status::unreadable;
            default: return input.input.channels>0?Status::selectable:Status::format;
        }
    }
    Open open(m::Id id,const mChoice& selected,const m::fs::path& path) noexcept override try {
        ++opens;
        intent=id; choice=selected;
        const r::Observation observed{selected.input,true,true,true};
        epoch=take.reserve(selected.input,observed,true);
        if (!epoch || !take.prepared(epoch,observed)) return Open::mayOwn;
        std::shared_ptr<voxgleam::recording::RawTakeSink> sink;
#if defined(__APPLE__) && defined(VOXGLEAM_BUILD_MAC_RAW_INPUT) && VOXGLEAM_BUILD_MAC_RAW_INPUT
        if(offerIdentity) {
            provenance::fd::Fd dir(::open(path.parent_path().c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_DIRECTORY));
            writer=provenance::Writer::begin({dir.get(),true},path,selected.input.rate);
            if(!writer) return Open::mayOwn;
            sink=writer;
        }
#endif
        if(!take.start(epoch,path,observed,std::move(sink))) return Open::mayOwn;
        if (failOpen) return Open::mayOwn;
        return Open::entered;
    } catch(...) { return Open::mayOwn; }
    r::Feed sample(std::uint64_t at) noexcept {
        const std::array<voxgleam::recording::Samples,2> lanes{left,right};
        return take.feed(epoch,{choice.input.input,choice.input.incarnation,at,
                       std::span(lanes).first(choice.input.channels),true,false});
    }
    bool stop() noexcept override { return take.stop(epoch); }
    void abort() noexcept override { ++aborts; take.revoke(epoch); service(); }
    void service() noexcept override {
        if (!epoch || hold) return;
        const auto phase=take.phase(epoch);
        if (phase==r::Phase::capturing || phase==r::Phase::stopping) return;
        if (const auto done=take.close(epoch,r::Drain::closedAndDrained)) {
            receipt=Result{intent-static_cast<m::Id>(corruptReceipt),*done};
#if defined(__APPLE__) && defined(VOXGLEAM_BUILD_MAC_RAW_INPUT) && VOXGLEAM_BUILD_MAC_RAW_INPUT
            if(writer) {
                try {
                    if(auto identity=writer->takeEvidence())
                        receipt->identity=std::make_shared<const provenance::Evidence>(std::move(*identity));
                } catch(...) {}
                writer.reset();
            }
#endif
            epoch=0;
        }
    }
    bool drained() const noexcept override { return !epoch; }
    std::optional<Result> result() noexcept override { return std::exchange(receipt,std::nullopt); }
};

int main() try {
    struct Scratch {
        m::fs::path path;
        ~Scratch(){ std::error_code ec; m::fs::remove_all(path,ec); }
    } scratch{m::fs::canonical(m::fs::temp_directory_path())/("vg-mac-cap-"+std::to_string(std::random_device{}()))};
    check(m::fs::create_directory(scratch.path),"private temp");
    const auto parent=scratch.path/m::fs::path(u8"干声 测试");
    check(m::fs::create_directory(parent),"unicode parent");
    auto mock=std::make_unique<Mock>();
    auto& native=*mock;
    m::Bridge bridge(std::move(mock));
    const auto ver=[&]{ return bridge.view().version; };
    check(!native.prompts && !native.opens && !native.reads,"startup was not inert");
    bridge.appear();
    check(!native.reads && !native.prompts && bridge.view().permission==m::ui::PermissionAction::askSystem,
          "appear asks or scans");
    using Status=m::InputStatus;
    const m::StreamFacts facts{128,48000,48000,2,1,4,32,true};
    auto wrong=facts;wrong.actual=16000;
    check(m::assessStream(facts,48000,2)==Status::selectable &&
          m::assessStream(wrong,48000,2)==Status::format,"actual stream rate not a nominal rate guess");
    wrong=facts;wrong.linearPcm=false;
    check(m::assessStream(wrong,48000,2)==Status::format,"non-PCM admitted");
    wrong=facts;wrong.period=0;
    check(m::assessStream(wrong,48000,2)==Status::format,"missing period admitted");
    wrong=facts;wrong.framesPerPacket=2;
    check(m::assessStream(wrong,48000,2)==Status::format,"packet shape admitted");
    auto rows=bridge.refresh(true);
    const auto requireRow=[&](unsigned object,std::string_view label,unsigned rate,Status status) {
        const auto found=std::find_if(rows.begin(),rows.end(),[&](const auto& row){return row.object==object;});
        check(found!=rows.end() && found->name==label && found->rate==rate && found->status==status &&
              found->selectable()==(status==Status::selectable),
              ("incorrect detected input or compatibility reason for object "+std::to_string(object)).c_str());
        if (status!=Status::selectable)
            check(!bridge.choose(ver(),found->catalog,found->object,0),"unsupported input became selected");
    };
    check(rows.size()==10 && !native.opens && !native.prompts && !bridge.choose(ver(),rows.front().catalog,40,0),
          "not an input, automatic open or prompt");
    requireRow(10,"Mac microphone",48000,Status::selectable);
    requireRow(22,"Same name",44100,Status::selectable);
    requireRow(31,"Same name",48000,Status::selectable);
    requireRow(32,"Virtual",48000,Status::transport);
    requireRow(33,"Bluetooth voice mode",16000,Status::unsupportedRate);
    requireRow(34,"USB high rate",96000,Status::unsupportedRate);
    requireRow(35,"Bluetooth pending",0,Status::unknownRate);
    requireRow(36,"USB two streams",48000,Status::streamLayout);
    requireRow(37,"USB unsupported format",48000,Status::format);
    requireRow(38,"USB metadata unavailable",48000,Status::unreadable);
    native.streamsChanged=true;
    check(!bridge.choose(ver(),rows.front().catalog,36,0),"a blocked row changed without explicit refresh");
    rows=bridge.refresh(true);
    requireRow(36,"USB two streams",48000,Status::selectable);
    const auto inventory=native.catalog;
    native.catalog={true,{inventory.rows[3]}}; // output-only hardware
    rows=bridge.refresh(true);
    check(rows.size()==1 && rows[0].status==Status::noInput && !rows[0].selectable() &&
          !bridge.choose(ver(),rows[0].catalog,rows[0].object,0),"empty sentinel acts like an endpoint");
    native.catalog={};
    rows=bridge.refresh(true);
    check(rows.size()==1 && rows[0].status==Status::scanFailed && !rows[0].selectable(),"read failure looked empty");
    native.catalog=inventory;
    rows=bridge.refresh(true);
    check(bridge.choose(ver(),rows.front().catalog,22,0),"headset choice");
    std::puts("PASS input feedback: physical inputs remain visible at reported rates; incompatible, missing and failed catalog states keep capture disabled");
    const auto folder=[&] {
        const auto request=bridge.chooseFolder(ver(),true);
        check(request && bridge.finishFolder(request,parent,true),"folder");
    };
    folder();
    struct Lease final : m::Bridge::TransportLease {
        bool valid=true;
        bool current() const noexcept override { return valid; }
    };
    const auto acquire=[] {return std::make_shared<Lease>();};
    check(!bridge.start(ver(),true,parent/"before",acquire()) && !native.opens,"start before grant");
    check(!bridge.askPermission(ver(),false) && bridge.askPermission(ver(),true),"explicit authorization click");
    check(!bridge.askPermission(ver(),true) && native.prompts==1,"overlapping permission");
    auto prior=native.reply.lock();
    bridge.leave();
    check(bridge.mayLeave(),"permission is not transport");
    prior->finish(); bridge.appear(); bridge.tick();
    check(!bridge.view().input.input && !native.opens && bridge.view().permission==m::ui::PermissionAction::askSystem,
          "late permission callback accepted");
    check(bridge.askPermission(ver(),true),"second prompt");
    native.reply.lock()->finish(); bridge.tick(); // OS reply without grant.
    check(bridge.view().access==Access::notDetermined && !native.opens,"callback treated as permission");
    native.permission=Access::granted; bridge.tick();
    check(!native.opens && bridge.view().access==Access::granted,"grant implicitly opens");
    rows=bridge.refresh(true);
    check(bridge.choose(ver(),rows.front().catalog,31,1),"USB right channel");
    folder();
    check(!bridge.start(ver()+1,true,parent/"stale",acquire()) &&
          !bridge.start(ver(),false,parent/"gesture",acquire()) &&
          !bridge.start(ver(),true,parent/"no-transport",{}) &&
          !bridge.start(ver(),true,scratch.path/"outside",acquire()) &&
          !native.opens,"preflight bypass");
    native.usbFormatLost=true;
    check(!bridge.start(ver(),true,parent/"format-changed",acquire()) && !native.opens &&
          !m::fs::exists(parent/"format-changed"),"layout changed after selection started capture");
    native.usbFormatLost=false;
    check(bridge.start(ver(),true,parent/"valid",acquire()) && native.choice.input.monoChannel==1,"start exact");
    check(native.sample(90)==r::Feed::queued && bridge.stop(ver(),true) &&
          native.sample(94)==r::Feed::stopBoundary,"actual RAW writer");
    bridge.tick();
    check(bridge.mayLeave() && bridge.view().publishedRaw==parent/"valid"/"raw.wav","positive drain");
    std::ifstream input(bridge.view().publishedRaw,std::ios::binary);
    const std::vector<unsigned char> wav{std::istreambuf_iterator<char>(input),{}};
    check(wav.size()==56 && wav.at(22)==1 && wav.at(34)==24 && wav.at(46)==0xc0 && wav.at(49)==0,
          "mono PCM24 right channel, no output blend");
    const auto before=native.opens;
    native.catalog.rows[2].uid="reused-object";
    check(!bridge.start(ver(),true,parent/"wrong",acquire()) && native.opens==before,"UID changed");
    rows=bridge.refresh(true);
    check(bridge.choose(ver(),rows.front().catalog,10,0),"built-in microphone");
    check(bridge.start(ver(),true,parent/"revoked",acquire()) && native.sample(0)==r::Feed::queued,
          "start built-in");
    native.permission=Access::denied; native.hold=true; bridge.tick();
    check(!bridge.mayLeave() && bridge.view().stage==m::ui::Stage::aborting && native.aborts>0 &&
          native.sample(4)!=r::Feed::queued,"revocation control");
    bridge.leave();
    check(!bridge.mayLeave() && !bridge.start(ver(),true,parent/"late",acquire()),"failed drain left/reopened");
    native.hold=false; bridge.tick();
    check(bridge.mayLeave() && bridge.view().publishedRaw.empty() && !m::fs::exists(parent/"revoked"),
          "revoked take published");
    native.permission=Access::granted; bridge.appear();
    rows=bridge.refresh(true);
    check(bridge.choose(ver(),rows.front().catalog,22,0),"headset again"); folder();
    check(bridge.start(ver(),true,parent/"gone",acquire()) && native.sample(0)==r::Feed::queued,"start headset");
    native.catalog.rows.erase(native.catalog.rows.begin()+1);
    bridge.tick();
    check(bridge.mayLeave() && bridge.view().publishedRaw.empty() && !m::fs::exists(parent/"gone"),
          "unplug must not fall back");
    rows=bridge.refresh(true);
    check(bridge.choose(ver(),rows.front().catalog,10,0),"reselect"); folder();
    auto authority=acquire();
    check(bridge.start(ver(),true,parent/"retired-transport",authority) && native.sample(0)==r::Feed::queued,
          "positive capture transport");
    authority->valid=false;
    bridge.tick();
    check(bridge.mayLeave() && bridge.view().publishedRaw.empty() && !m::fs::exists(parent/"retired-transport"),
          "transport authority revoked");
    check(bridge.start(ver(),true,parent/"old-receipt",acquire()) && native.sample(0)==r::Feed::queued &&
          bridge.stop(ver(),true) && native.sample(4)==r::Feed::stopBoundary,"prepare stale receipt");
    native.corruptReceipt=true; bridge.tick();
    check(bridge.mayLeave() && bridge.view().publishedRaw.empty(),"accepted another intent's receipt");
    native.failOpen=true; native.hold=true;
    auto pending=acquire();
    const auto retained=std::weak_ptr<Lease>(pending);
    check(!bridge.start(ver(),true,parent/"partial-open",std::move(pending)) && !bridge.mayLeave() &&
          !retained.expired(),"partial open dropped authority before drain");
    native.hold=false; bridge.tick();
    check(bridge.mayLeave() && retained.expired() && !m::fs::exists(parent/"partial-open"),
          "partial open leaked live ownership after drain");
#if defined(__APPLE__) && defined(VOXGLEAM_BUILD_MAC_RAW_INPUT) && VOXGLEAM_BUILD_MAC_RAW_INPUT
    check(::chmod(parent.c_str(),0700)==0,"APFS fixture directory private");
    native.failOpen=native.corruptReceipt=false;
    native.offerIdentity=true;
    const auto seal=[&](const char* name) {
        check(bridge.start(ver(),true,parent/name,acquire()) && native.sample(0)==r::Feed::queued,
              "explicit writer open");
        check(!bridge.savedIdentityAvailable(ver()) && !bridge.savedIdentityCurrent(ver()),"active take has no offer");
        check(bridge.stop(ver(),true) && native.sample(4)==r::Feed::stopBoundary,"exact stop");
        bridge.tick();
        check(bridge.view().stage==m::ui::Stage::saved && bridge.savedIdentityAvailable(ver()),"positive offer");
        return ver();
    };
    const auto saved=seal("owned");
    check(!bridge.savedIdentityAvailable(saved+1) && !bridge.takeSavedIdentity(saved+1,true) &&
          !bridge.takeSavedIdentity(saved,false) && bridge.savedIdentityAvailable(saved),"stale read did not consume");
    auto receipt=bridge.takeSavedIdentity(saved,true);
    check(receipt && receipt->identity && receipt->intent==native.intent &&
          receipt->take.lease && receipt->identity->frames==4 &&
          !bridge.savedIdentityAvailable(saved) && bridge.savedIdentityCurrent(saved) &&
          !bridge.takeSavedIdentity(saved,true),"only matching click consumed; authority remains");
    native.permission=Access::denied;
    check(!bridge.savedIdentityCurrent(saved),"live deny invalidates claimed context");
    native.permission=Access::granted;
    check(!bridge.savedIdentityCurrent(saved),"observed revocation cannot resurrect former context");
    const auto next=seal("next-owner");
    check(next!=saved && !bridge.savedIdentityCurrent(saved) && bridge.savedIdentityAvailable(next),
          "new exact capture cannot adopt old context");
    bridge.leave();
    check(!bridge.savedIdentityAvailable(next) && !bridge.savedIdentityCurrent(next),"leave revokes both scope and offer");
    std::puts("PASS saved-identity query, one-shot claim, live revocation and old-view rejection");
#endif
    std::cout << "PASS Mac capture bridge: explicit TCC, exact input, positive drain, real mono PCM24, "
                 "revocation/removal, late reply, stale receipt, no fallback/output\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr<<"FAIL "<<e.what()<<'\n'; return 1;
}
