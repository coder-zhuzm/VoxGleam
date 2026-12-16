#include "core/rack/wasapi_backing_lane.hpp"
#include <iostream>
#include <stdexcept>

namespace rack=voxgleam::rack;
namespace wa=rack::wasapi;
namespace b=wa::backing;
namespace {
void check(bool ok,const char* label) { if(!ok) throw std::runtime_error(label); }

struct Room {
    wa::CatalogSession scope;
    const wa::EndpointCatalog catalog=wa::EndpointCatalog::fromRegistry(
        std::array{wa::RegistryEndpoint{wa::Flow::capture,true,L"in",L"cap-id",L"USB",
                                        {1,2,3,{4}},false},
                   wa::RegistryEndpoint{wa::Flow::playback,true,L"ear",L"render-id",L"USB",
                                        {1,2,3,{4}},false}},scope.lease());
    [[nodiscard]] wa::MetadataBinding binding() const {
        const auto rows=catalog.choices();
        check(rows.size()==2,"synthetic pair rows");
        const auto pair=catalog.choose(rows[0],rows[1]);
        check(pair.has_value(),"synthetic exact pair");
        auto bound=catalog.validateMetadataOnly(*pair);
        check(bound.has_value(),"synthetic lease");
        return std::move(*bound);
    }
};
[[nodiscard]] std::shared_ptr<b::Lane> select(unsigned count=512) {
    voxgleam::app::SourceRevision revision{};
    revision.totalFrames=count; revision.sampleRate=48000; revision.channels=2;
    rack::PreparedRackBacking file{revision,{48000,std::vector<float>(count,.25f),std::vector<float>(count,-.5f)}};
    auto wrong=revision; ++wrong.fileBytes;
    check(!b::Lane::select(file,wrong) && file.audio.left.size()==count,"stale WAV revision");
    auto selected=b::Lane::select(file,revision);
    check(selected && !selected->reviewPlay() && selected->status().pcmHeld &&
          selected->status().state==b::State::selected,"selection cannot autoplay");
    return selected;
}
struct FakeSink {
    std::array<float,256> frame{};
    bool audible{};
    [[nodiscard]] b::Stamp stage(b::Lane& lane,const b::Witness& w) {
        frame.fill(0.f); audible=false;
        return lane.mix(w,std::as_writable_bytes(std::span(frame)));
    }
    void stopOrSubmit(b::Lane& lane,const b::Witness& w,b::Stamp s,bool canRelease=true,bool lateStop=false) {
        const auto reserved=lane.finalCheck(w,s);
        if(lateStop) lane.stop(); // stop between initial ticket check and final send
        const auto allowed=reserved && lane.readyToRelease(w,s);
        if(!allowed || !canRelease) frame.fill(0.f); // same fail-silent branch used by native owner
        audible=std::any_of(frame.begin(),frame.end(),[](float v){return v!=0.f;});
        lane.finished(w,s,canRelease,allowed && canRelease);
    }
};
b::Witness tick(rack::Id id,rack::Id block,
                std::wstring_view out=L"ear") {return {id,block,L"in",out,48000,128};}

void mountingAndPlay() {
    Room room;
    auto song=select();
    FakeSink sink;
    const auto fresh=tick(7,1);
    check(song->bind(7,room.binding(),48000,128) && !song->reviewPlay(),"binding is not play");
    sink.stopOrSubmit(*song,fresh,sink.stage(*song,fresh));
    check(!sink.audible && song->status().state==b::State::ready,"first validated callback is silent");
    const auto review=song->reviewPlay();
    check(review.has_value(),"review only available after real fake-sink acknowledgement");
    check(!song->play(*review,b::PlayConsent::absent),"unconfirmed action ignored");
    const auto idle=tick(7,2);
    sink.stopOrSubmit(*song,idle,sink.stage(*song,idle));
    check(!sink.audible && song->status().frame==0,"review alone is silent");
    check(song->play(*review,b::PlayConsent::explicitPlay),"confirmed Play");
    check(!song->play(*review,b::PlayConsent::explicitPlay),"single-use approval");
    const auto playing=tick(7,3);
    sink.stopOrSubmit(*song,playing,sink.stage(*song,playing));
    check(sink.audible && sink.frame[0]==.25f*.0625f && sink.frame[1]==-.5f*.0625f &&
          song->status().frame==128,"file reaches only the confirmed stereo packet");
    const auto racingStop=tick(7,4);
    const auto staged=sink.stage(*song,racingStop);
    check(staged.mixed,"build a packet before late stop");
    sink.stopOrSubmit(*song,racingStop,staged,true,true);
    check(!sink.audible && song->status().pcmHeld && !song->play(*review,b::PlayConsent::explicitPlay),
          "Stop prevents stale block or stale Play, but retains the asset");
    const auto stopped=tick(7,5);
    sink.stopOrSubmit(*song,stopped,sink.stage(*song,stopped));
    check(!sink.audible && song->status().frame==0,"stop rewinds at the next verified block");
    song->revoke(7);
    check(!song->closed(8,rack::CloseReceipt::closedAndDrained) &&
          !song->closed(7,rack::CloseReceipt::unknown) && song->status().pcmHeld,
          "different generation and unknown native close do not release");
    check(song->closed(7,rack::CloseReceipt::closedAndDrained) && !song->status().pcmHeld &&
          song->status().state==b::State::released,"positive exact close releases");
}

void invalidationAndClose() {
    Room room;
    auto song=select(),other=select();
    check(song->bind(9,room.binding(),48000,128),"bound first");
    FakeSink sink;
    const auto fresh=tick(9,1);
    sink.stopOrSubmit(*song,fresh,sink.stage(*song,fresh));
    const auto ok=song->reviewPlay();
    check(ok.has_value() && !other->play(*ok,b::PlayConsent::explicitPlay),"review asset scoped");
    check(song->play(*ok,b::PlayConsent::explicitPlay),"approved only first");
    const auto stale=tick(8,99);
    check(!sink.stage(*song,stale).block && song->status().state==b::State::playing,"stale epoch no packet");
    const auto wrong=tick(9,2,L"not-ear");
    check(!sink.stage(*song,wrong).block && song->status().state==b::State::closing &&
          !sink.audible,"different actual endpoint revokes");
    check(!song->closed(9,rack::CloseReceipt::failed) && song->status().pcmHeld &&
          song->status().state==b::State::quarantined,"failed close quarantined");
    check(!song->closed(9,rack::CloseReceipt::closedAndDrained),"failed close not papered over");
    check(other->bind(10,room.binding(),48000,128),"second independent fixture");
    const auto t=tick(10,1);
    const auto block=sink.stage(*other,t);
    room.scope.revoke(); // after stage, before final native send
    sink.stopOrSubmit(*other,t,block);
    check(!sink.audible && other->status().state==b::State::closing,"scope revocation suppresses reserved block");
    check(other->closed(10,rack::CloseReceipt::closedAndDrained),"replacement drains exactly");
}

void noRepeatAndEof() {
    Room room;
    auto song=select(4);
    FakeSink sink;
    check(song->bind(12,room.binding(),48000,128),"short file bound");
    auto t=tick(12,1); sink.stopOrSubmit(*song,t,sink.stage(*song,t));
    const auto review=song->reviewPlay();
    check(review.has_value() && song->play(*review,b::PlayConsent::explicitPlay),"short file Play");
    t=tick(12,2);
    const auto stamp=sink.stage(*song,t);
    sink.stopOrSubmit(*song,t,stamp);
    check(sink.audible && sink.frame[8]==0.f && song->status().frame==4 &&
          song->status().state==b::State::ready,"EOF pads once and returns to explicit Play");
    check(!song->play(*review,b::PlayConsent::explicitPlay) && !song->finalCheck(t,stamp),
          "stale EOF approval and repeated native block invalid");
    t=tick(12,3); const auto rejected=sink.stage(*song,t);
    sink.stopOrSubmit(*song,t,rejected,false);
    check(!sink.audible && song->status().state==b::State::closing && song->status().pcmHeld,
          "SDK rejection fails silent and retains file");
}
}

int main() try {
    mountingAndPlay(); invalidationAndClose(); noRepeatAndEof();
    std::cout<<"PASS synthetic WASAPI backing lane; no COM, device, file access or host\n";
    return 0;
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
