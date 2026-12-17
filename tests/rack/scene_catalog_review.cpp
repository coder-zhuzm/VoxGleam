// Synthetic owner receipts only. No worker, file, plug-in or audio route is opened.
#include "core/rack/scene_assembly.hpp"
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
}
int main() try {
    approveOnlyExact();
    staleOrAmbiguous();
    transport();
    std::puts("PASS stamped scene-only approval: exact identity, single use, refresh/revoke, malformed or ambiguous reply, transport");
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr,"%s\n",e.what());
    return 1;
}
