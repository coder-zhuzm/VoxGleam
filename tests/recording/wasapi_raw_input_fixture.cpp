// Pure synthetic test: no OS permission check, no COM or WASAPI calls, only
// fake endpoint rows/packets and the real RAW-only PCM24 file writer.
#include "core/recording/wasapi_raw_input.hpp"
#ifdef _WIN32
#include "core/recording/wasapi_raw_packet_windows.hpp"
#endif
#include <fstream>
#include <iostream>
#include <iterator>
#include <random>
#include <stdexcept>

namespace {
namespace wr=voxgleam::recording::wasapi_raw;
namespace wa=voxgleam::rack::wasapi;
namespace raw=voxgleam::recording::raw_input;
namespace fs=std::filesystem;
void check(bool x,const char* why) { if (!x) throw std::runtime_error(why); }
struct Temp {
    fs::path root;
    Temp() {
        const auto base=fs::canonical(fs::temp_directory_path());
        std::random_device number;
        for (unsigned i=0;i<8;++i) {
            const auto name=base/("vg-wasapi-raw-proof-"+std::to_string(number()));
            if (fs::create_directory(name)) {root=name; return;}
        }
        throw std::runtime_error("cannot isolate test destination");
    }
    ~Temp(){if (!root.empty()) {std::error_code ignored; fs::remove_all(root,ignored);}}
};
unsigned le(const std::vector<unsigned char>& b,std::size_t i,unsigned count) {
    unsigned r=0;
    for (unsigned n=0;n<count;++n) r|=static_cast<unsigned>(b.at(i+n))<<(8*n);
    return r;
}
#ifdef _WIN32
void sdkBoundary() {
    WAVEFORMATEX fmt{WAVE_FORMAT_IEEE_FLOAT,2,48000,384000,8,32,0};
    auto format=wr::captureFormat(fmt);
    check(format.sharedFloat32 && format.rate==48000 && format.channels==2,"SDK interleaved format");
    fmt.wFormatTag=WAVE_FORMAT_PCM;
    check(!wr::captureFormat(fmt).sharedFloat32,"PCM cannot masquerade as float");
    const auto silent=wr::borrowPacket(nullptr,100,AUDCLNT_BUFFERFLAGS_SILENT,110,format);
    const auto missingTime=wr::borrowPacket(nullptr,1,AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR,110,format);
    const auto gap=wr::borrowPacket(nullptr,1,AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY,110,format);
    const auto newer=wr::borrowPacket(nullptr,1,0x80000000u,110,format);
    check(silent.silent && silent.positionKnown && silent.interleaved.empty() &&
         !missingTime.positionKnown && gap.discontinuity && newer.discontinuity,"SDK packet flags");
}
#endif
}

int main() try {
#ifdef _WIN32
    sdkBoundary();
#endif
    constexpr wa::ContainerId headphone{5,6,7,{8}};
    const wa::RegistryEndpoint builtIn{wa::Flow::capture,true,L"native-mic",L"stable-mic",L"Microphone Array",{},false,
                                      wa::EndpointKind::microphone};
    const wa::RegistryEndpoint headset{wa::Flow::capture,true,L"native-headset",{},L"Bluetooth Headset",headphone,false,
                                      wa::EndpointKind::headset};
    const wa::RegistryEndpoint speaker{wa::Flow::playback,true,L"native-output",{},L"Speaker",{},false,wa::EndpointKind::speakers};
    const std::array rows{builtIn,headset,speaker};
    wa::CatalogSession epoch;
    const auto scope=epoch.lease();
    const auto catalog=wa::EndpointCatalog::fromRegistry(rows,scope);
    check(!wa::EndpointCatalog::fromRegistry(rows).chooseCapture(1) &&
          !catalog.chooseCapture(0) && !catalog.chooseCapture(3),"unscoped and render not selectable for capture");
    const auto selected=catalog.chooseCapture(2);
    check(selected && selected->matchesNativeVerification(L"native-mic",L"stable-mic") && catalog.choices().empty(),
          "unpaired microphone selection should not depend on an output");
    check(catalog.chooseCapture(1)->matchesNativeVerification(L"native-headset",L""),"session-only headset");
    auto sameLabel=builtIn; sameLabel.currentId=L"replacement";
    const auto replaced=wa::EndpointCatalog::fromRegistry(std::array{headset,sameLabel,speaker},scope);
    check(!replaced.containsCapture(*selected) && !selected->matchesNativeVerification(L"replacement",L"stable-mic"),
          "same-name replacement cannot reuse exact selection");
    const auto ambiguous=wa::EndpointCatalog::fromRegistry(std::array{builtIn,sameLabel,speaker},scope);
    check(!ambiguous.chooseCapture(1) && !ambiguous.chooseCapture(2),"duplicate stable IDs blocked");

    const raw::Choice mic{1,2,3,48000,2,1};
    wr::Request request{*selected,mic,false};
    check(wr::authorize(request,wr::Access::allowed,true)==wr::Admission::missingConsent,"no explicit Start");
    request.approvedNow=true;
    check(wr::authorize(request,wr::Access::unknown,true)==wr::Admission::permissionUnknown &&
          wr::authorize(request,wr::Access::promptedOrRequired,true)==wr::Admission::permissionUnknown &&
          wr::authorize(request,wr::Access::denied,true)==wr::Admission::permissionDenied &&
          wr::authorize(request,wr::Access::allowed,false)==wr::Admission::staleInput &&
          wr::authorize(request,wr::Access::allowed,true)==wr::Admission::readyForExplicitOpen,"approval gates");
    const wr::CheckedInput native{L"native-mic",2,3,true,true,{48000,2,8,true}};
    const auto valid=wr::observe(request,native,wr::Access::allowed);
    check(valid.available && valid.nativePlanarFloat32,"trusted prepared observation");
    auto wrong=native; wrong.exactId=L"replacement";
    check(!wr::observe(request,wrong,wr::Access::allowed).available,"different native handle");
    wrong=native; wrong.format.rate=44100;
    check(!wr::observe(request,wrong,wr::Access::allowed).nativePlanarFloat32,"rate changed");
    wrong=native; wrong.captureFlow=false;
    check(!wr::observe(request,wrong,wr::Access::allowed).available,"render cannot be selected");

    Temp temp;
    raw::Take take;
    const auto start=[&](const fs::path& path) {
        const auto lease=take.reserve(mic,valid,true);
        check(lease && take.prepared(lease,valid) && take.start(lease,path,valid),"raw owner handoff");
        return std::make_unique<wr::PlanarPacket>(*selected,mic,lease);
    };
    const auto goodHome=temp.root/"good";
    auto converter=start(goodHome);
    constexpr std::uint64_t origin=(std::uint64_t{1}<<35)+50;
    constexpr std::array<float,4> interleaved{.25f,.5f,.125f,-.5f};
    const auto bytes=std::as_bytes(std::span(interleaved));
    const auto packet=wr::PacketView{bytes,2,origin,true,false,false};
    check(converter->submit(take,native,wr::Access::allowed,packet)==raw::Feed::queued,"actual packet not retained");
    check(converter->submit(take,native,wr::Access::allowed,{{},2,origin+2,true,false,true})==raw::Feed::queued,
          "known silent packet should become zero");
    check(take.stop(1) &&
          converter->submit(take,native,wr::Access::allowed,{{},2,origin+4,true,false,true})==raw::Feed::stopBoundary,
          "next native packet identifies Stop boundary");
    check(!take.close(1,raw::Drain::unknown) && !fs::exists(goodHome),"unsafe publication before drain");
    const auto sealed=take.close(1,raw::Drain::closedAndDrained);
    check(sealed && sealed->writer.status==voxgleam::recording::TakeStatus::published &&
          sealed->firstFrame==origin && sealed->endFrame==origin+4,"exact four frame receipt");
    const auto mono=goodHome/"raw.wav";
    std::ifstream f(mono,std::ios::binary);
    const std::vector<unsigned char> wav{std::istreambuf_iterator<char>(f),{}};
    check(wav.size()==56 && le(wav,22,2)==1 && le(wav,24,4)==48000 && le(wav,34,2)==24 &&
          le(wav,44,3)==0x400000u && le(wav,47,3)==0xc00000u &&
          le(wav,50,3)==0 && le(wav,53,3)==0 &&
          std::distance(fs::directory_iterator(goodHome),fs::directory_iterator{})==1,
          "raw.wav must preserve selected channel, mute, rate, sample count, and no other stems");

    using Phase=raw::Phase;
    const auto fault=[&](std::uint64_t id,const wr::CheckedInput& seen,wr::Access access,wr::PacketView corrupt,Phase why){
        const auto path=temp.root/("bad-"+std::to_string(id));
        auto stream=start(path);
        check(stream->submit(take,seen,access,corrupt)==raw::Feed::rejected &&
               take.phase(id)==why && !take.close(id,raw::Drain::unknown),"fail closed");
        const auto receipt=take.close(id,raw::Drain::closedAndDrained);
        check(receipt && !receipt->writer.frames && !fs::exists(path),"fault published a file");
    };
    fault(2,native,wr::Access::denied,packet,Phase::revoked);
    fault(3,native,wr::Access::allowed,{bytes,2,origin,false,false,false},Phase::frameGap);
    fault(4,native,wr::Access::allowed,{bytes,2,origin,true,true,false},Phase::frameGap);
    fault(5,native,wr::Access::allowed,{bytes.first(2),2,origin,true,false,false},Phase::invalidBlock);
    wrong=native; wrong.incarnation=4;
    fault(6,wrong,wr::Access::allowed,packet,Phase::revoked);
    fault(7,native,wr::Access::allowed,{{},2049,origin,true,false,true},Phase::invalidBlock);
    epoch.revoke();
    check(!catalog.containsCapture(*selected) && !catalog.chooseCapture(2) &&
          wr::authorize(request,wr::Access::allowed,true)==wr::Admission::staleInput,"topology or session revocation");
    std::cout<<"PASS precise unpaired Windows capture identity and scope; explicit consent and privacy failures; interleaved and silent raw PCM24; exact stop/drain and corruption reject\n";
} catch(const std::exception& e) {
    std::cerr<<"FAIL "<<e.what()<<'\n'; return 1;
}
