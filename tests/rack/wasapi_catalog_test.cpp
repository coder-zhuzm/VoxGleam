#include "core/rack/wasapi_catalog.hpp"
#include <iostream>
#include <set>
#include <stdexcept>

using namespace voxgleam::rack::wasapi;
namespace {
constexpr ContainerId deviceA{1,2,3,{4}},deviceB{5,6,7,{8}};
RegistryEndpoint endpoint(Flow flow,const wchar_t* id,const wchar_t* stable,ContainerId group=deviceA) {
    return {flow,true,id,stable,L"USB Audio",group,false};
}
void require(bool b,const char* why) {
    if(!b) throw std::runtime_error(why);
}
}
int main() {
    const auto inA=endpoint(Flow::capture,L"capture-a",L"stable-cap-a");
    const auto outA=endpoint(Flow::playback,L"render-a",L"stable-out-a");
    const auto inB=endpoint(Flow::capture,L"capture-b",L"stable-cap-b",deviceB);
    const auto outB=endpoint(Flow::playback,L"render-b",L"stable-out-b",deviceB);
    const std::array registry{outB,inA,outA,inB};
    const auto catalog=EndpointCatalog::fromRegistry(registry);
    require(catalog.counts().capture==2 && catalog.counts().playback==2 &&
            catalog.counts().sameContainerPairs==2 && catalog.counts().selectablePairs==2,"pair counts");
    const auto choices=catalog.choices();
    require(choices.size()==4,"same-named endpoints must remain distinct");
    std::set<std::wstring> labels;
    for(const auto& c:choices) {
        labels.insert(c.label());
        require(!c.sessionOnlyIdentity() && c.label().find(L"stable-")==std::wstring::npos &&
                c.label().find(L"capture-")==std::wstring::npos && c.label().find(L"render-")==std::wstring::npos,
                "labels must not expose either ID");
    }
    require(labels.size()==4,"unambiguous labels, including duplicate friendly names");
    const auto pair=catalog.choose(choices[0],choices[2]);
    require(pair && !pair->sessionOnlyIdentity(),"explicit paired selection");
    require(!catalog.choose(choices[0],choices[3]),"cross-container selection must fail");
    require(!catalog.choose(choices[2],choices[0]),"reversed directions must fail");
    require(!catalog.choose(choices[0],choices[0]),"same endpoint must fail");
    auto relabel=std::array{inA,outA,inB,outB};
    relabel[0].friendlyName=L"Renamed";
    const auto fresh=EndpointCatalog::fromRegistry(relabel);
    const auto matched=fresh.validateMetadataOnly(*pair);
    require(matched && matched->captureIdForNativeBinding()==inA.currentId &&
            matched->playbackIdForNativeBinding()==outA.currentId,"reordered and renamed catalog rebinds exact IDs");
    const auto pickedAgain=fresh.choose(choices[0],choices[2]);
    require(pickedAgain.has_value(),"display labels are not selectors");
    auto changed=relabel;
    changed[0].currentId=L"different-installation";
    require(!EndpointCatalog::fromRegistry(changed).validateMetadataOnly(*pair),"updated installation requires re-selection");
    changed=relabel;
    changed[0].stableId=L"Stable-cap-a";
    require(!EndpointCatalog::fromRegistry(changed).validateMetadataOnly(*pair),"stable ID comparison is exact case-sensitive");
    changed=relabel;
    changed[1].container=deviceB;
    require(!EndpointCatalog::fromRegistry(changed).validateMetadataOnly(*pair),"moved endpoint must fail");
    changed=relabel;
    changed[1].active=false;
    require(!EndpointCatalog::fromRegistry(changed).validateMetadataOnly(*pair),"disabled endpoint must fail");
    changed=relabel;
    changed[1].flow=Flow::capture;
    require(!EndpointCatalog::fromRegistry(changed).validateMetadataOnly(*pair),"incorrect flow must fail");
    require(!EndpointCatalog::fromRegistry(std::array{inA,inB,outB}).validateMetadataOnly(*pair),"disconnected endpoint must fail");
    auto ambiguous=std::array{inA,outA,inB,outB,inB};
    ambiguous.back().stableId=L"stable-cap-a";
    auto damaged=EndpointCatalog::fromRegistry(ambiguous);
    require(!damaged.validateMetadataOnly(*pair),"duplicate stable ID anywhere active invalidates identity");
    ambiguous.back().stableId=L"some-other-stable";
    ambiguous.back().currentId=outA.currentId;
    damaged=EndpointCatalog::fromRegistry(ambiguous);
    require(!damaged.validateMetadataOnly(*pair),"duplicate current ID invalidates identity");
    auto untrusted=inA;
    untrusted.container={0,0,0,{255,255,255,255,255,255,255,255}};
    require(EndpointCatalog::fromRegistry(std::array{untrusted,outA}).counts().sameContainerPairs==0,
            "reserved system container cannot be paired");

    auto legacyIn=inA, legacyOut=outA;
    legacyIn.stableId.clear(); legacyOut.stableId.clear();
    const std::array legacy{legacyIn,legacyOut};
    const auto noScope=EndpointCatalog::fromRegistry(legacy);
    require(noScope.counts().sameContainerPairs==1 && noScope.counts().selectablePairs==0 &&
            noScope.choices().empty(),"counted as metadata, not durable choice");
    CatalogSession screen;
    const auto lease=screen.lease();
    auto scoped=EndpointCatalog::fromRegistry(legacy,lease);
    require(scoped.choices().size()==2 && scoped.counts().selectablePairs==1 &&
            scoped.choices()[0].sessionOnlyIdentity(),"explicit active session only");
    const auto legacyPair=scoped.choose(scoped.choices()[0],scoped.choices()[1]);
    require(legacyPair && legacyPair->sessionOnlyIdentity(),"session-only choice marked");
    const auto checked=EndpointCatalog::fromRegistry(legacy,lease).validateMetadataOnly(*legacyPair);
    require(checked && checked->captureIdForNativeBinding()==legacyIn.currentId,"same lease revalidates fresh metadata");
    CatalogSession otherScreen;
    require(!EndpointCatalog::fromRegistry(legacy,otherScreen.lease()).validateMetadataOnly(*legacyPair),
            "another session must not re-use its selection");
    require(!EndpointCatalog::fromRegistry(legacy).validateMetadataOnly(*legacyPair),"no session fallback");
    const auto scopedStable=EndpointCatalog::fromRegistry(std::array{inA,outA},lease);
    const auto stablePair=scopedStable.choose(scopedStable.choices()[0],scopedStable.choices()[1]);
    require(stablePair && !EndpointCatalog::fromRegistry(legacy,lease).validateMetadataOnly(*stablePair),
            "existing stable choice must not silently downgrade");
    auto malformed=legacyIn;
    malformed.malformedStableId=true;
    const auto malformedCatalog=EndpointCatalog::fromRegistry(std::array{malformed,legacyOut},lease);
    require(malformedCatalog.choices().empty(),
            "malformed StableId is not eligible for a fallback");
    auto mixed=EndpointCatalog::fromRegistry(std::array{legacyIn,outA},lease);
    const auto mixedPair=mixed.choose(mixed.choices()[0],mixed.choices()[1]);
    require(mixedPair && mixedPair->sessionOnlyIdentity(),"mixed roles must still be treated as session-only");
    screen.revoke();
    require(scoped.choices().empty() && scoped.counts().selectablePairs==0 &&
            !scoped.validateMetadataOnly(*legacyPair) && checked->captureIdForNativeBinding().empty(),
            "revocation also invalidates outstanding bindings");
    const auto revoked=EndpointCatalog::fromRegistry(legacy,lease);
    require(revoked.choices().empty(),"revoked lease cannot make new options");
    CatalogSession::Lease handedOff;
    {
        CatalogSession temporaryOwner;
        handedOff=temporaryOwner.lease();
    }
    const auto afterTeardown=EndpointCatalog::fromRegistry(legacy,handedOff);
    require(afterTeardown.choices().empty(),"destroyed owner cancels worker lease");
    std::vector<RegistryEndpoint> excess(EndpointCatalog::maxRecords+1,inA);
    const auto oversized=EndpointCatalog::fromRegistry(excess);
    require(oversized.choices().empty(),"bound registry input");
    std::cout << "PASS exact identities, duplicate labels, flow/group, stale and revoked session rejection; no live-readiness inference\n";
}
