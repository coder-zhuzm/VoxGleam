// Hardware-free core fixture. The JUCE host fixture shares the same exact-client fakes.
#include "reviewed_capture_fake.hpp"

int main() try {
    Temp folder;
    auto sdk=std::make_shared<SDK>();
    const auto cookies=std::make_shared<Cookies>();
    const auto permission=std::make_shared<Grant>();
    auto exclusive=std::make_shared<Exclusive>();
    w::Bridge off(sdk,cookies,permission,false,w::Mode::retainedReviewCandidate);
    off.appear();
    check(off.refresh(true).empty() && !off.mayReview(),"candidate default off");
    w::Bridge bridge(sdk,cookies,permission,true,w::Mode::retainedReviewCandidate);
    bridge.appear();
    const auto v=[&]{return bridge.view().version;};
    const auto wait=[&](auto predicate,const char* why){
        for(int i=0;i<650 && !predicate();++i) {
            bridge.tick();std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        bridge.tick();check(predicate(),why);
    };
    const auto authorize=[&]{
        const auto rows=bridge.refresh(true);
        check(rows.size()==2 && !rows[1].rate && !rows[1].channels &&
              !bridge.choose(v(),rows[1].catalog,rows[1].object,0) &&
              !bridge.chooseExact(v(),rows[1].catalog,rows[1].object,false) &&
              bridge.chooseExact(v(),rows[1].catalog,rows[1].object,true),"shape unknown exact row");
        const auto selected=bridge.selectedUnformattedRow();
        check(selected && selected->object==rows[1].object && !selected->channels,"shown exact identity, not a format");
        const auto pick=bridge.chooseFolder(v(),true);
        check(bridge.finishFolder(pick,folder.p,true),"review folder");
        check(!bridge.mayReview() && !bridge.verifiedFormat() && bridge.askPermission(v(),true),"authorization gesture");
        bridge.tick();
        check(bridge.mayReview() && !bridge.view().mayStart,"authorized but no review/record");
    };
    const auto review=[&]{
        check(!bridge.reviewFormat(v(),false) && bridge.reviewFormat(v(),true),"explicit Review");
        wait([&]{return bridge.verifiedFormat()==stereo;},"verified format");
        check(!bridge.view().mayStart && !bridge.confirmChannel(v(),2,true) &&
              !bridge.confirmChannel(v(),1,false) && bridge.confirmChannel(v(),1,true) &&
              bridge.view().mayStart,"separate exact channel");
    };
    authorize(); review();
    check(!sdk->state.ports && !sdk->legacyShapeCalls && !sdk->legacyTakes &&
          !bridge.start(v(),false,folder.p/"not-action",exclusive),"review never starts a client");
    check(bridge.start(v(),true,folder.p/"good",exclusive),"third positive Start");
    wait([&]{return bridge.view().stage==w::ui::Stage::recording;},"actual start");
    sdk->state.packets=1;
    wait([&]{return sdk->state.released==1;},"captured packet");
    check(bridge.stop(v(),true),"stop button");
    sdk->state.packets=2;
    wait([&]{return bridge.mayLeave();},"positive drain");
    const auto path=folder.p/"good"/"raw.wav";
    check(bridge.view().publishedRaw==path && !bridge.verifiedFormat(),"format consumed");
    std::ifstream wav(path,std::ios::binary);
    const std::vector<unsigned char> b{std::istreambuf_iterator<char>(wav),{}};
    check(b.size()==50 && b.at(22)==1 && b.at(34)==24 && b.at(46)==0x40 && b.at(49)==0xc0,"exact right PCM24");
    const auto prepared=sdk->state.prepared.load();
    const auto started=sdk->state.started.load();
    for(unsigned caseNo=0;caseNo<4;++caseNo){
        sdk->state.packets=0;
        authorize();review();
        sdk->state.finalMask=caseNo==0;
        sdk->state.lateMask=caseNo==1;
        sdk->state.staleOnPrepare=caseNo==2;
        sdk->state.unbound=caseNo==3;
        const auto rejected=folder.p/("mask-"+std::to_string(caseNo));
        check(bridge.start(v(),true,rejected,exclusive),"separate authorized start intent");
        wait([&]{return bridge.mayLeave();},"failed format closed");
        check(sdk->state.started==started && sdk->state.prepared==prepared && !w::fs::exists(rejected) &&
              bridge.view().publishedRaw.empty(),"mask-only drift admitted Initialize");
    }
    sdk->state.staleOnPrepare=false;
    sdk->state.unbound=false;
    authorize();
    sdk->state.readBarrier=true;
    check(bridge.reviewFormat(v(),true),"read enters exact worker");
    wait([&]{return sdk->state.reading.load();},"review barrier");
    check(bridge.cancel(v(),true) && !bridge.mayLeave() && !bridge.verifiedFormat(),"await review acknowledgement");
    sdk->state.readBarrier=false;
    wait([&]{return bridge.mayLeave();},"cancelled review returned");
    check(!bridge.verifiedFormat() && !bridge.view().mayStart,"late review resurrected grant");
    authorize();review();
    ++permission->revision;
    bridge.tick();
    wait([&]{return bridge.mayLeave();},"withdrawn reviewed client drains");
    check(!bridge.verifiedFormat() && !bridge.start(v(),true,folder.p/"revoked",exclusive),"stale grant started");
    std::cout<<"PASS exact retained WinRT review: unknown shape selection, separate gestures, same worker, "
               "no fallback, mask before Initialize, mono PCM24, cancel and revocation.\n";
} catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
