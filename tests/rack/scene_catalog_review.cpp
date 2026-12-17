// Synthetic owner receipts and disposable local archives. No plug-in or audio route is opened.
#include "core/rack/scene_recovery.hpp"
#include <cstdio>
#include <stdexcept>

namespace rs=voxgleam::rack::scene;
namespace sc=voxgleam::rack::scan;
namespace {
void check(bool b,const char* why) { if (!b) throw std::runtime_error(why); }

rs::ScannedModule module(sc::Ticket ticket=7,unsigned version=19,unsigned uidLast=21,
                         const char* name="Synthetic EQ") {
    rs::Digest hash{};
    hash.back()=static_cast<std::uint8_t>(version);
    sc::Uid uid{};
    uid.back()=static_cast<std::uint8_t>(uidLast);
#ifdef _WIN32
    const auto root=sc::fs::path(L"C:/Synthetic");
#else
    const auto root=sc::fs::path("/synthetic");
#endif
    return {ticket,root/(std::to_string(ticket)+".vst3"),hash,hash,{ticket,sc::Status::listed,{{uid,name}}}};
}
rs::PluginKey key(const rs::ScannedModule& record) { return {record.response.classes[0].uid,record.before}; }
rs::Snapshot saved(const rs::PluginKey& key) {
    rs::Snapshot snapshot;
    snapshot.current.slots[0]=rs::Insert{key,false,{}};
    return snapshot;
}
void approveOnlyExact() {
    rs::Assembly a(rs::TransportBinding::noInAppTransportsInThisBuild);
    const std::array observations{module(),module(8,22)};
    const auto first=key(observations[0]),other=key(observations[1]);
    check(a.acceptCatalog(a.beginCatalogRefresh(),observations,{}),"scan stages");
    check(a.reviewableForConfiguration(first) && a.reviewableForConfiguration(other) &&
          !a.catalog()[0].forConfiguration().allowed &&
          a.previewRestore(saved(first)).error==rs::Error::blocked,"valid metadata starts blocked");
    const auto review=a.beginConfigurationReview(first);
    check(review && !a.catalog()[0].configurationApproved,"review has no side effect");
    check(!a.finishConfigurationReview({review->ticket,other},true) &&
          !a.finishConfigurationReview({review->ticket+1,first},true),"wrong key or ticket");
    check(!a.finishConfigurationReview(*review,false) &&
          !a.finishConfigurationReview(*review,true),"negative answer consumed exactly once");
    const auto confirmed=a.beginConfigurationReview(first);
    check(confirmed && a.finishConfigurationReview(*confirmed,true) &&
          !a.finishConfigurationReview(*confirmed,true),"affirmative answer consumed exactly once");
    check(a.catalog()[0].forConfiguration().allowed && !a.catalog()[0].candidate.allowed &&
          !a.catalog()[1].forConfiguration().allowed && !a.reviewableForConfiguration(first) &&
          bool(a.previewRestore(saved(first))) && a.previewRestore(saved(other)).error==rs::Error::blocked,
          "one exact version allowed only for configuration, not live inventory");
    check(!a.editor().snapshot().current.slots[0],"never adds automatically");
    const auto refresh=a.beginCatalogRefresh();
    check(a.catalog().empty() && a.acceptCatalog(refresh,observations,{}) &&
          a.previewRestore(saved(first)).error==rs::Error::blocked,"refresh discards old approval");
}
void staleOrAmbiguous() {
    rs::Assembly a(rs::TransportBinding::noInAppTransportsInThisBuild);
    auto obs=module();
    const auto exact=key(obs);
    const auto add=[&]{return a.acceptCatalog(a.beginCatalogRefresh(),{&obs,1},{});};
    check(add(),"stage for refresh");
    const auto stale=a.beginConfigurationReview(exact);
    const auto older=a.beginCatalogRefresh();
    const auto current=a.beginCatalogRefresh();
    check(stale && !a.finishConfigurationReview(*stale,true) &&
          !a.acceptCatalog(older,{&obs,1},{}) && a.catalog().empty() &&
          a.acceptCatalog(current,{&obs,1},{}) && !a.finishConfigurationReview(*stale,true),
          "late review or scan cannot publish refreshed rows");
    const auto revoked=a.beginConfigurationReview(exact);
    a.revokeCatalog();
    check(revoked && !a.finishConfigurationReview(*revoked,true) && a.catalog().empty(),"revoked review");
    check(add(),"restage");
    const auto left=a.beginConfigurationReview(exact);
    a.cancelConfigurationReview();
    check(left && !a.finishConfigurationReview(*left,true) && !a.catalog()[0].configurationApproved,"cancelled view");
    const std::array duplicated{obs,module(8)};
    check(a.acceptCatalog(a.beginCatalogRefresh(),duplicated,{}) &&
          !a.beginConfigurationReview(exact) &&
          a.previewRestore(saved(exact)).error==rs::Error::ambiguous,"no approval for ambiguous exact identities");
    check(add(),"stage before malformed scan");
    auto bad=obs;
    auto g=a.beginCatalogRefresh();
    ++bad.after[0];
    check(!a.acceptCatalog(g,{&bad,1},{}) && a.catalog().empty() &&
          !a.acceptCatalog(g,{&obs,1},{}),"bad stamp fails atomically; no previous result");
    bad=obs;
    bad.response.classes.push_back(bad.response.classes[0]);
    g=a.beginCatalogRefresh();
    check(!a.acceptCatalog(g,{&bad,1},{}) && a.catalog().empty(),"duplicate class inside same reply rejected");
}
void transport() {
    using Owner=rs::TransportOwner;
    using Phase=rs::TransportPhase;
    rs::Assembly a;
    const auto obs=module();
    const auto exact=key(obs);
    check(a.acceptCatalog(a.beginCatalogRefresh(),{&obs,1},{}) && !a.beginConfigurationReview(exact),
          "unknown transport cannot approve");
    check(a.accept(Owner::recording,{1,Phase::stoppedAndDrained}) && !a.beginConfigurationReview(exact) &&
          a.accept(Owner::streaming,{1,Phase::stoppedAndDrained}),"both stops required");
    const auto late=a.beginConfigurationReview(exact);
    check(late && a.accept(Owner::recording,{2,Phase::opening}) && a.locked() &&
          a.accept(Owner::recording,{3,Phase::stoppedAndDrained}) && !a.locked() &&
          !a.finishConfigurationReview(*late,true),"even a transient transport lock invalidates review");
    const auto next=a.beginConfigurationReview(exact);
    check(next && a.finishConfigurationReview(*next,true),"explicit new review after drain");
    const auto refresh=a.beginCatalogRefresh();
    check(a.acceptCatalog(refresh,{&obs,1},{&exact,1}) && a.catalog()[0].candidate.allowed &&
          !a.beginConfigurationReview(exact),"independent approval remains separate and already usable");
}

void catalogueActions() {
    using Status=rs::ConfigurationStatus;
    using Phase=rs::CatalogPhase;
    using E=rs::Error;
    using Owner=rs::TransportOwner;
    using Transport=rs::TransportPhase;
    rs::Assembly a(rs::TransportBinding::noInAppTransportsInThisBuild);
    auto& e=a.forOwnedPanel();
    const std::array rows{module(10,1,11),module(11,2,12),module(12,3,13),
                          module(13,3,13),module(14,4,14)};
    const auto first=key(rows[0]),second=key(rows[1]),independent=key(rows[4]),dupe=key(rows[2]);
    check(a.catalogPhase()==Phase::unavailable && a.catalog().empty(),"no source is not an installation report");
    const auto reload=[&] {
        const auto g=a.beginCatalogRefresh();
        check(a.catalogPhase()==Phase::pending && !a.beginConfigurationReview(first) &&
              !a.beginConfigurationReview(first,true),"pending bytes are not approval");
        check(a.acceptCatalog(g,rows,{&independent,1}) && a.catalogPhase()==Phase::reviewed,"catalog receipt");
    };
    const auto g=a.beginCatalogRefresh();
    check(a.acceptCatalog(g,{},{}) && a.catalogPhase()==Phase::reviewed && a.catalog().empty(),
          "verified empty data is distinct from no source");
    reload();
    check(a.configurationStatus(first)==Status::notApproved && a.configurationStatus(independent)==Status::independent &&
          a.configurationStatus(dupe)==Status::collision && !a.beginConfigurationReview(dupe) &&
          !a.beginConfigurationReview(dupe,true) && !a.beginConfigurationReview(independent,true),
          "only one exact temporary permit is revocable");
    const auto enable=[&](auto key) {
        const auto review=a.beginConfigurationReview(key);
        check(review && a.finishConfigurationReview(*review,true) && a.configurationStatus(key)==Status::temporary,
              "existing config-only opt-in");
    };
    enable(first);
    enable(second);
    const std::array valid{rs::Candidate{first,true},rs::Candidate{second,true},rs::Candidate{independent,true}};
    auto original=saved(first);
    original.current.slots[1]=rs::Insert{second,true,{0,1,255}};
    original.current.slots[3]=rs::Insert{independent,false,{7,0}};
    original.current.extraEq[1].db=2.5;
    original.users.push_back({u8"原场景",original.current});
    check(bool(e.restore(original,valid)),"prime editor and library");
    auto withdraw=a.beginConfigurationReview(first,true);
    check(withdraw && !a.finishConfigurationReview({withdraw->ticket,first,false},true) &&
          !a.finishConfigurationReview(*withdraw,false) && !a.finishConfigurationReview(*withdraw,true) &&
          a.configurationStatus(first)==Status::temporary,"action binding, cancel, replay");
    withdraw=a.beginConfigurationReview(first,true);
    reload();
    enable(first);
    enable(second);
    check(withdraw && !a.finishConfigurationReview(*withdraw,true) &&
          a.configurationStatus(first)==Status::temporary,"old decision cannot withdraw a new grant");
    withdraw=a.beginConfigurationReview(first,true);
    check(withdraw && a.finishConfigurationReview(*withdraw,true) &&
          a.configurationStatus(first)==Status::notApproved && a.configurationStatus(second)==Status::temporary &&
          a.configurationStatus(independent)==Status::independent &&
          rs::archive::encode(e.snapshot())==rs::archive::encode(original),"withdraw one, leave approvals and bytes intact");
    withdraw=a.beginConfigurationReview(second,true);
    a.requireTransportOwners();
    check(withdraw && e.removeSlot(0).error==E::locked && !a.finishConfigurationReview(*withdraw,true) &&
          a.accept(Owner::recording,{1,Transport::stoppedAndDrained}) && e.removeSlot(0).error==E::locked &&
          a.accept(Owner::streaming,{1,Transport::stoppedAndDrained}),"both stop receipts required");
    withdraw=a.beginConfigurationReview(second,true);
    check(withdraw && a.finishConfigurationReview(*withdraw,true),"explicit new review from stopped owners");
    check(e.replace(e.snapshot().users[0].scene,std::array{rs::Candidate{first,false},rs::Candidate{second,false},rs::Candidate{independent,true}}).error==E::blocked,"normal recall still checks all slots");
    check(e.removeSlot(0) && e.removeSlot(0).error==E::notFound && e.removeSlot(4).error==E::notFound,
          "explicit single-slot removal allowed even with unresolved neighbor");
    original.current.slots[0].reset();
    check(rs::archive::encode(e.snapshot())==rs::archive::encode(original) &&
          e.replace(e.snapshot().current,rs::Inventory(valid).subspan(2)).slot==1,
          "only the intended slot is removed; full validation still active");
    check(bool(e.removeSlot(1)),"remove remaining stale slot");
    original.current.slots[1].reset();
    check(rs::archive::encode(e.snapshot())==rs::archive::encode(original),"kept independent slot and original scene");
    std::puts("PASS catalogue states, exact single temporary withdrawal, stale decisions, stopped partial removal");
}

struct Temp final {
    std::filesystem::path root;
    Temp() {
        namespace fs=std::filesystem;
        const auto base=fs::canonical(fs::temp_directory_path());
        for(unsigned i=0;i<16;++i) {
            const auto candidate=base/("vg-scene-recovery-"+std::to_string(std::random_device{}()));
            if(fs::create_directory(candidate)) {root=candidate;break;}
        }
        check(!root.empty(),"could not reserve fixture directory");
    }
    ~Temp() {if(!root.empty()) {std::error_code ec; std::filesystem::remove_all(root,ec);}}
};

void recoverUserScene(rs::Assembly& a,const rs::Snapshot& original,const rs::Snapshot& actual,
                      const rs::PluginKey& approved,const auto& reload) {
    using E=rs::Error;
    using Owner=rs::TransportOwner;
    using Phase=rs::TransportPhase;

    // The file repair retained the library exactly. Recover that individual
    // scene now, without repeating any file operation or changing the draft.
    auto& e=a.forOwnedPanel();
    check(bool(e.restore(actual,std::array{rs::Candidate{approved,true}})),"load corrected library");
    const auto begin=[&] {
        const auto r=a.beginUserRecovery(0);
        check(r && r->plan.reviewedCatalog && r->plan.slots==std::array{E::missing,E::blocked,E::ambiguous,E::ok},
              "review every unavailable user slot, including bypassed and different builds");
        return *r;
    };
    auto review=begin();
    a.cancelUserRecovery();
    check(!a.finishUserRecovery(review,u8"撤销"),"cancelled user review committed");
    review=begin();
    auto forgedReview=review;
    forgedReview.plan.slots[3]=E::missing;
    check(!a.finishUserRecovery(forgedReview,u8"错槽"),"changed consent accepted");
    check(a.finishUserRecovery(review,actual.users[0].name).error==E::duplicateName &&
          !a.finishUserRecovery(review,u8"重放"),"duplicate rejection did not consume the confirmation");
    check(a.finishUserRecovery(begin(),u8"  ").error==E::invalid,"blank name accepted");
    review=begin();
    check(a.accept(Owner::streaming,{4,Phase::active}) && !a.beginUserRecovery(0) &&
          a.accept(Owner::streaming,{5,Phase::stoppedAndDrained}) &&
          !a.finishUserRecovery(review,u8"过期"),"transient lock did not invalidate user review");
    review=begin();
    reload();
    check(!a.finishUserRecovery(review,u8"旧目录"),"refreshed catalog accepted stale consent");
    review=begin();
    check(e.saveAs(u8"已占用") && !a.finishUserRecovery(review,u8"已占用") &&
          e.erase(u8"已占用"),"concurrent name collision overwrote a scene");
    review=begin();
    const std::array configuration{rs::Candidate{approved,true}};
    auto replacement=actual;
    replacement.users[0].scene.extraEq[1].db=-1;
    check(e.restore(replacement,configuration) && !a.finishUserRecovery(review,u8"错场景") &&
          e.restore(actual,configuration),"same name and slot errors authorized a different scene");
    check(rs::archive::encode(e.snapshot())==rs::archive::encode(actual),"failed attempts changed library");
    review=begin();
    check(a.finishUserRecovery(review,u8"新场景") && !a.finishUserRecovery(review,u8"不可重用"),
          "explicit single-use recovery failed");
    auto bank=actual;
    bank.users.push_back({u8"新场景",actual.current});
    check(rs::archive::encode(e.snapshot())==rs::archive::encode(bank) && !a.catalog()[1].configurationApproved &&
          !a.beginUserRecovery(1) && !a.beginUserRecovery(2),"wrong copy, active draft, state, position or permission");
    check(e.replace(e.snapshot().users.back().scene).error==E::missing &&
          e.replace(e.snapshot().users.back().scene,configuration),"explicit recall must recheck inventory");
    bank.current={};
    while (bank.users.size()<rs::maxUserScenes)
        bank.users.push_back({std::u8string(1,static_cast<char8_t>('A'+bank.users.size())),{}});
    check(e.restore(bank) && a.finishUserRecovery(begin(),u8"超限").error==E::tooLarge &&
          e.snapshot().users.size()==rs::maxUserScenes,"full library accepted a copy");
    // 3 MiB retained: storing a copy fits 8 MiB but recalling would need 9.
    rs::Snapshot heavy;
    heavy.users.push_back(original.users[0]);
    for (unsigned i=1;i<4;++i)
        heavy.users[0].scene.slots[i]=rs::Insert{approved,false,rs::Bytes(rs::maxSlotBytes,1)};
    check(bool(e.restore(heavy)),"seed large user scene");
    const auto sizeReview=a.beginUserRecovery(0);
    check(sizeReview && a.finishUserRecovery(*sizeReview,u8"超限").error==E::tooLarge &&
          e.snapshot().users.size()==1,"unrecallable copy should not be added");
    std::puts("PASS user scene: slot consent, stale/cancel/replay, name conflict, source identity, explicit recall and limits");
}

void recoveryCopies() {
    namespace fs=std::filesystem;
    using E=rs::Error;
    using Owner=rs::TransportOwner;
    using Phase=rs::TransportPhase;
    const auto refuse=[](auto action,const char* message) {
        try {action();} catch(const voxgleam::app::detail::Cancelled&) {return;}
        catch(const std::exception&) {return;}
        throw std::runtime_error(message);
    };
    Temp temp;
    auto original=saved(key(module(10,1,11)));
    original.current.slots[0]->bypass=true;
    original.current.slots[0]->state={11,11};
    original.current.slots[1]=rs::Insert{key(module(11,2,12)),false,{12,12}};
    original.current.slots[2]=rs::Insert{key(module(12,3,13)),false,{13,13}};
    original.current.slots[3]=rs::Insert{key(module(13,4,14)),false,{14,14}};
    original.current.mic.gain=.75f;
    original.current.effects.eq[0].db=3;
    original.users.push_back({u8"原始场景",original.current});
    rs::archive::backup(temp.root,"original",original);
    const auto source=rs::archive::folder(temp.root,"original");
    const auto sourceBytes=rs::archive::encode(original);
    const auto target=rs::StagedSceneRecovery::selectDestination(temp.root);
    const auto stage=[&](std::string_view name,const rs::RecoveryPlan& plan) {
        return rs::StagedSceneRecovery::prepare(source,target,name,original,plan);
    };
    const auto exists=[&](std::string_view name){return fs::exists(rs::archive::folder(temp.root,name));};
    rs::Assembly a;
    check(!a.previewRecovery(original) &&
          a.accept(Owner::recording,{1,Phase::stoppedAndDrained}) && !a.previewRecovery(original) &&
          a.accept(Owner::streaming,{1,Phase::stoppedAndDrained}),"require both stopped receipts");
    const auto noCatalog=a.previewRecovery(original);
    check(noCatalog && !noCatalog->reviewedCatalog &&
          noCatalog->slots==std::array{E::missing,E::missing,E::missing,E::missing},"unknown inventory is explicit");
    const auto initial=rs::archive::encode(a.editor().snapshot());
    const std::array rows{module(20,19,11),module(21,2,12),module(22,3,13),module(23,3,13),module(24,4,14)};
    const auto approved=key(rows[4]);
    const auto reload=[&] {
        const auto g=a.beginCatalogRefresh();
        check(!a.previewRecovery(original) && a.acceptCatalog(g,rows,{&approved,1}),"catalog transition");
        const auto p=a.previewRecovery(original);
        check(p && p->reviewedCatalog && p->slots==std::array{E::missing,E::blocked,E::ambiguous,E::ok},
              "distinguish mismatched, blocked, ambiguous and exact approved slots");
        return *p;
    };
    auto plan=reload();
    auto pending=stage("discard",plan);
    check(!exists("discard"),"staging is not publication");
    pending.reset();
    check(!exists("discard"),"cancelled stage became a backup");
    std::stop_source cancelled;
    cancelled.request_stop();
    refuse([&]{(void)rs::StagedSceneRecovery::prepare(source,target,"cancel",original,plan,
                                                     cancelled.get_token());},"cancelled worker staged data");
    check(!exists("cancel"),"cancelled worker published");
    refuse([&]{(void)rs::StagedSceneRecovery::prepare(source,rs::StagedSceneRecovery::selectDestination(source),
                                                     "nested",original,plan);},
           "repair would modify original directory");

    pending=stage("locked",plan);
    check(a.accept(Owner::recording,{2,Phase::active}),"recording becomes active");
    refuse([&]{(void)pending->publish(a,plan);},"busy transport allowed publication");
    check(a.accept(Owner::recording,{3,Phase::stoppedAndDrained}),"recording drained again");
    refuse([&]{(void)pending->publish(a,plan);},"an earlier approval survived activity");
    pending.reset();
    check(!exists("locked"),"transport failure published");
    plan=reload();
    pending=stage("catalog-revoked",plan);
    const auto old=plan;
    plan=reload(); // identical diagnoses, but not the same reviewed session view
    refuse([&]{(void)pending->publish(a,old);},"catalog change wasn't fenced");
    pending.reset();
    check(!exists("catalog-revoked"),"stale catalog published");

    pending=stage("unknown-staged-file",plan);
    fs::path unexpected;
    for(const auto& entry:fs::directory_iterator(temp.root))
        if(entry.path().filename().string().starts_with(".voxgleam-pending")) unexpected=entry.path()/"extra";
    check(!unexpected.empty(),"no private stage");
    std::ofstream(unexpected)<<"outside archive";
    refuse([&]{(void)pending->publish(a,plan);},"unexpected staged payload published");
    check(!exists("unknown-staged-file") && fs::remove(unexpected),"unexpected payload was not preserved");
    pending.reset();

    pending=stage("collision",plan);
    const auto collision=rs::archive::folder(temp.root,"collision");
    fs::create_directory(collision);
    std::ofstream(collision/"keep")<<"original";
    refuse([&]{(void)pending->publish(a,plan);},"overwrote existing output");
    pending.reset();
    check(fs::exists(collision/"keep") && !fs::exists(collision/"bank.vgsc"),"collision target changed");

    const auto destination=temp.root/"selected-parent";
    fs::create_directory(destination);
    const auto select=rs::StagedSceneRecovery::selectDestination(destination);
    pending=rs::StagedSceneRecovery::prepare(source,select,"parent-changed",original,plan);
    const auto leaf=fs::directory_iterator(destination)->path().filename();
    fs::rename(destination,temp.root/"moved-parent");
    fs::create_directory(destination);
    fs::create_directory(destination/leaf);
    std::ofstream(destination/leaf/"bank.vgsc")<<"unrelated";
    refuse([&]{(void)rs::StagedSceneRecovery::prepare(source,select,"before-write",original,plan);},
           "changed target reached the worker");
    refuse([&]{(void)pending->publish(a,plan);},"replacement parent published");
    pending.reset();
    check(fs::exists(destination/leaf/"bank.vgsc") && !fs::exists(destination/"vg-scenes-parent-changed"),
          "failed stage must not delete an unrelated entry in a replacement directory");

    pending=stage("partially-changed",plan);
    std::ofstream(source/"bank.vgsc",std::ios::app)<<"changed by fixture";
    refuse([&]{(void)pending->publish(a,plan);},"source changed after staging");
    refuse([&]{(void)stage("unreviewed",plan);},"source differed from preview");
    pending.reset();
    check(!exists("partially-changed") && !exists("unreviewed"),"changed source published");
    std::ofstream out(source/"bank.vgsc",std::ios::binary|std::ios::trunc);
    out.write(reinterpret_cast<const char*>(sourceBytes.data()),static_cast<std::streamsize>(sourceBytes.size()));
    out.close();

    pending=stage("corrected",plan);
    auto forged=plan;
    forged.slots[3]=E::missing;
    refuse([&]{(void)pending->publish(a,forged);},"unreviewed change to a valid slot");
    const auto written=pending->publish(a,plan);
    check(written==rs::archive::folder(temp.root,"corrected"),"explicit new directory");
    refuse([&]{(void)pending->publish(a,plan);},"reused a completed consent");
    auto want=original;
    for(unsigned i=0;i<3;++i) want.current.slots[i].reset();
    const auto actual=rs::archive::readBackup(temp.root,"corrected");
    check(rs::archive::encode(actual)==rs::archive::encode(want) && a.previewRestore(actual) &&
          rs::archive::encode(rs::archive::readBackup(temp.root,"original"))==sourceBytes &&
          rs::archive::encode(a.editor().snapshot())==initial && !a.catalog()[1].configurationApproved,
          "only reviewed slots may change; original bytes, library, editor and approvals must stay");
    for(const auto& entry:fs::directory_iterator(temp.root))
        check(!entry.path().filename().string().starts_with(".voxgleam-pending"),"stranded staged data");
    recoverUserScene(a,original,actual,approved,reload);
}
}
int main() try {
    approveOnlyExact();
    staleOrAmbiguous();
    transport();
    recoveryCopies();
    catalogueActions();
    std::puts("PASS stamped scene-only approval: exact identity, single use, refresh/revoke, malformed or ambiguous reply, transport");
    std::puts("PASS scene recovery: preview all unavailable slots, atomic new copy, exact current consent, unchanged original/bank/configuration");
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr,"%s\n",e.what());
    return 1;
}
