#include "core/rack/wasapi_preflight.hpp"
#include "core/rack/stream_session.hpp"
#ifdef _WIN32
#include "core/rack/wasapi_format_windows.hpp"
#endif
#include <iostream>
#include <stdexcept>

namespace ws=voxgleam::rack::wasapi;
namespace wd=ws::inspect_detail;
namespace rack=voxgleam::rack;
using Code=ws::InspectStatus;
namespace {
void check(bool ok,const char* why) { if (!ok) throw std::runtime_error(why); }
constexpr ws::ContainerId box{10,2,3,{1}};
using Rows=std::array<ws::RegistryEndpoint,2>;
Rows rows(bool legacy=false) {
    return {{{ws::Flow::capture,true,L"capture-1",legacy?L"":L"in1",L"USB",box},
             {ws::Flow::playback,true,L"playback-1",legacy?L"":L"out1",L"USB",box}}};
}
ws::PairChoice select(const Rows& registry,ws::CatalogSession::Lease lease={}) {
    const auto catalog=ws::EndpointCatalog::fromRegistry(registry,lease);
    const auto choices=catalog.choices();
    check(choices.size()==2,"catalog choices");
    const auto pair=catalog.choose(choices[0],choices[1]);
    check(pair.has_value(),"explicit pair selection");
    return *pair;
}
struct Fake {
    Rows registry=rows();
    ws::CatalogSession::Lease lease{};
    unsigned resolves{},reads{},failAt{},stopAt{},revokeAt{},driftAt{};
    bool changed{},throws{};
    std::stop_source cancellation;
    ws::CatalogSession* scope{};
    Code failure{Code::serviceFailure};
    ws::EngineSnapshot capture{48000,1,4,128,480,16,64,512};
    ws::EngineSnapshot playback{48000,2,3,128,480,16,64,512};
    wd::BindingRead resolve(const ws::PairChoice& choice,std::stop_token) {
        if (++resolves==2 && changed) registry[1].stableId=L"substitute";
        return {ws::EndpointCatalog::fromRegistry(registry,lease).validateMetadataOnly(choice)};
    }
    wd::SnapshotRead read(const ws::MetadataBinding& binding,ws::Flow flow,std::stop_token) {
        ++reads;
        const bool input=flow==ws::Flow::capture;
        check(input==((reads%2)==1),"role order");
        check(binding.captureIdForNativeBinding()==L"capture-1" &&
              binding.playbackIdForNativeBinding()==L"playback-1","exact IDs only");
        if (throws) throw std::runtime_error("injected");
        if (reads==failAt) return {{},failure,123};
        if (reads==stopAt) cancellation.request_stop();
        if (reads==revokeAt) scope->revoke();
        auto data=input?capture:playback;
        if (reads==driftAt) ++data.rate;
        return {data};
    }
};
constexpr ws::InspectRequest request{ws::InspectConsent::inspectSelectedPair,48000,128,0};
ws::Inspection inspect(Fake& f,Code wanted,ws::InspectRequest req=request) {
    const auto result=wd::inspect(f,select(rows()),req,f.cancellation.get_token());
    check(result.status==wanted && !result.mayStart() && result.clock==rack::Clock::unknown,
          "wrong reason or unsafe start");
    return result;
}
void matrix() {
    for (const unsigned rate:{44100,48000}) for (const unsigned frames:{128,256}) {
        Fake f;
        f.capture.rate=f.playback.rate=rate;
        f.capture.frames=f.playback.frames=frames;
        auto req=request; req.rate=rate; req.frames=frames;
        const auto r=inspect(f,Code::clockUnverified,req);
        check(r.pair && r.pair->capture==f.capture && r.pair->playback==f.playback &&
              f.resolves==2 && f.reads==4,"full two-pass observation");
        // Even if a future caller has obtained explicit route consent and
        // prepared a deinterleaver, this report cannot prove synchrony.
        const rack::DeviceRoute chosen{1,2,3,rate,frames,0};
        const rack::StreamFacts facts{chosen,rate,rate,frames,frames,1,2,
            rack::Layout::interleavedFloat32,r.clock,true,true,true};
        check(rack::preflight(chosen,facts)==rack::PlanState::syncUnverified,"clock must block");
        rack::StreamSession session;
        check(session.select(chosen) && session.begin(chosen,{facts,
            rack::Monitoring::reviewedSoftwareOnly})==0 && session.state()==rack::StreamState::idle,
            "clockless pair issued open ticket");
    }
}
void faults() {
    { Fake f; inspect(f,Code::notRequested,{}); check(!f.resolves,"silent automatic inspection"); }
    { Fake f; auto req=request; req.frames=64; inspect(f,Code::invalidRequest,req);
      check(!f.resolves,"invalid request contacted port"); }
    { Fake f; f.cancellation.request_stop(); inspect(f,Code::cancelled); check(!f.resolves,"late cancel"); }
    { Fake f; f.changed=true; check(!inspect(f,Code::staleSelection).pair,"stale metadata escaped"); }
    { Fake f; f.registry[1].currentId=L"Playback-1"; inspect(f,Code::staleSelection);
      check(!f.reads,"case mismatch reached port"); }
    { Fake f; f.registry[1].container.first=22; inspect(f,Code::staleSelection); }
    { Fake f; f.registry[0].active=false; inspect(f,Code::staleSelection); }
    { Fake f; f.registry[1].flow=ws::Flow::capture; inspect(f,Code::staleSelection); }
    { Fake f; f.throws=true; inspect(f,Code::serviceFailure); }
    { Fake f; f.capture.channels=2; f.capture.channelMask=3; auto req=request; req.monoChannel=2;
      inspect(f,Code::unsupportedChannel,req); }
    { Fake f; f.capture.channelMask=0; inspect(f,Code::unsupportedChannel); }
    { Fake f; f.playback.channelMask=12; inspect(f,Code::unsupportedChannel); }
    { Fake f; f.playback.rate=44100; inspect(f,Code::rateMismatch); }
    { Fake f; f.capture.frames=480; const auto r=inspect(f,Code::periodMismatch);
      check(r.pair && r.pair->capture.frames==480,"mismatch not visible"); }
    { Fake f; f.capture.minimum=160; inspect(f,Code::invalidPeriod); }
    { Fake f; f.playback.fundamental=0; inspect(f,Code::invalidPeriod); }
    { Fake f; f.capture.maximum=100; inspect(f,Code::invalidPeriod); }
    { Fake f; f.playback.fundamental=7; inspect(f,Code::invalidPeriod); }
    for (unsigned step=1;step<=4;++step) {
        Fake stopped;
        stopped.stopAt=step;
        check(!inspect(stopped,Code::cancelled).pair && stopped.reads==step,"late result after cancellation");
        Fake drift;
        drift.driftAt=step;
        check(!inspect(drift,Code::observationChanged).pair,"changing metadata accepted");
        for (auto code:{Code::client3Unavailable,Code::denied,Code::busy,Code::disconnected,
                       Code::serviceFailure,Code::unsupportedFormat,Code::staleSelection}) {
            Fake f; f.failAt=step; f.failure=code;
            const auto result=inspect(f,code);
            check(!result.pair && f.reads==step && result.nativeCode==123 &&
                  result.faultFlow==(step%2?ws::Flow::capture:ws::Flow::playback),
                  "fault was retried, obscured, or leaked partial observation");
        }
    }
}
void scoped() {
    for (unsigned step=0;step<=4;++step) {
        ws::CatalogSession scope,foreign;
        Fake f;
        f.registry=rows(true); f.lease=scope.lease(); f.scope=&scope;
        const auto pair=select(f.registry,f.lease);
        if (!step) {
            f.lease=foreign.lease();
            check(wd::inspect(f,pair,request).status==Code::staleSelection && !f.reads,"foreign lease");
            f.lease=scope.lease();
            check(wd::inspect(f,pair,request).status==Code::clockUnverified,"same live lease");
        } else {
            f.revokeAt=step;
            const auto r=wd::inspect(f,pair,request);
            check(r.status==Code::staleSelection && !r.pair && f.reads==step,"retired lease");
        }
    }
}
#ifdef _WIN32
void nativeStructures() {
    // No native enumeration, activation or capture. These calls short-circuit
    // before COM, even on a runner on which real endpoints happen to exist.
    const auto selection=select(rows());
    check(ws::inspectSharedPair(selection,{}).status==Code::notRequested,"consent gate");
    std::stop_source stop; stop.request_stop();
    check(ws::inspectSharedPair(selection,request,{},stop.get_token()).status==Code::cancelled,
          "stop before COM");
    WAVEFORMATEXTENSIBLE x{};
    auto& fmt=x.Format;
    fmt.wFormatTag=WAVE_FORMAT_EXTENSIBLE;
    fmt.cbSize=sizeof(WAVEFORMATEXTENSIBLE)-sizeof(WAVEFORMATEX);
    fmt.nChannels=2; fmt.nSamplesPerSec=48000; fmt.wBitsPerSample=32;
    fmt.nBlockAlign=8; fmt.nAvgBytesPerSec=384000;
    x.SubFormat={3,0,0x10,{0x80,0,0,0xaa,0,0x38,0x9b,0x71}};
    x.Samples.wValidBitsPerSample=32; x.dwChannelMask=3;
    check(wd::normalize(fmt)==wd::SharedFormat{48000,2,3},"extensible float");
    x.SubFormat.Data1=1; check(!wd::normalize(fmt),"integer PCM accepted");
    x.SubFormat.Data1=3; x.dwChannelMask=0; check(!wd::normalize(fmt),"unassigned channels");
    x.dwChannelMask=3; x.Samples.wValidBitsPerSample=24;
    check(!wd::normalize(fmt),"precision mismatch");
    x.Samples.wValidBitsPerSample=32; fmt.cbSize=1; check(!wd::normalize(fmt),"short header");
    fmt.wFormatTag=WAVE_FORMAT_IEEE_FLOAT; fmt.cbSize=0;
    check(wd::normalize(fmt)==wd::SharedFormat{48000,2,3},"plain float");
    fmt.nBlockAlign=4; check(!wd::normalize(fmt),"bad stride");
    check(wd::failureOf(E_ACCESSDENIED)==Code::denied &&
          wd::failureOf(AUDCLNT_E_DEVICE_IN_USE)==Code::busy &&
          wd::failureOf(AUDCLNT_E_DEVICE_INVALIDATED)==Code::disconnected &&
          wd::failureOf(AUDCLNT_E_UNSUPPORTED_FORMAT)==Code::unsupportedFormat,
          "HRESULT mapping");
}
#endif
} // namespace
int main() try {
    matrix(); faults(); scoped();
#ifdef _WIN32
    nativeStructures();
#endif
    std::cout<<"PASS selected-pair inspection: exact ID, scope, stale/cancel, format/period, "
               "28 staged failures, 4 matching duplex snapshots denied a start ticket; no audio I/O\n";
} catch (const std::exception& error) {
    std::cerr<<error.what()<<'\n';
    return 1;
}
