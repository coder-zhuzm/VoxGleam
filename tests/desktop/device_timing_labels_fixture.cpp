// Genuine JUCE labels shared by both device GUIs, driven with mock owner data.
// No native platform/OS device calls or displayed desktop window.
#include "apps/desktop/device_timing_labels.hpp"
#include "core/rack/mac_device_owner.hpp"
#include <iostream>
#include <stdexcept>

namespace t=desktop::device_timing;
namespace ca=voxgleam::rack::core_audio;
namespace rk=voxgleam::rack;
using namespace std::chrono_literals;
static void require(bool b,const char* label) { if (!b) throw std::runtime_error(label); }

int main() try {
    juce::ScopedJuceInitialiser_GUI gui;
    juce::Label format,detail,capture,playback;
    constexpr t::Time now{};
    ca::MacDeviceOwner<ca::DuplexMonitor> owner; // deliberately no backend
    const auto revision=owner.beginRefresh();
    const ca::Catalog mock{{rk::InventoryStatus::ok,1,1,1},{{"synthetic-only",3,48000,128}}};
    require(owner.acceptCatalog(revision,mock) && owner.select(revision,1,2),
            "mock owner accepted exact ordinary selection");
    auto mac=owner.view();
    require(!mac.actualFormatVerified && !mac.mayReviewConnection && !mac.mayStop,
            "read-only owner cannot connect or claim verified callback");
    auto nominal=t::estimate({t::Source::coreAudioCatalog,mac.rate,mac.frames,revision,now},revision,now);
    t::presentMac(format,detail,mac.physicalInput,nominal,false,true);
    require(format.getText().contains(t::text("目录名义格式")) &&
            format.getText().contains("48000 Hz") && !format.getText().contains(t::text("双声道输出")) &&
            detail.getText().contains("2.67 ms") && detail.getText().contains(t::measuredUnknown()) &&
            detail.getTooltip().contains("kAudioDevicePropertyBufferFrameSize"),"nominal UI must not claim live format or latency");

    auto newRequest=owner.beginRefresh();
    auto stale=t::estimate({t::Source::coreAudioCatalog,mac.rate,mac.frames,revision,now},owner.catalogRevision(),now);
    t::presentMac(format,detail,mac.physicalInput,stale,false,false);
    require(!format.getText().contains("48000") && !detail.getText().contains("ms"),
            "refresh pending removes old duration");
    require(owner.acceptCatalog(newRequest,mock), "second mock refresh");
    auto realish=t::estimate({t::Source::coreAudioVerifiedBlock,48000,128,newRequest,now},newRequest,now+125ms);
    t::presentMac(format,detail,2,realish,false,true);
    require(format.getText().contains(t::text("已核验回调格式")) &&
            detail.getText().contains(t::text("单块")) &&
            detail.getText().contains(t::measuredUnknown()),"mock proven format still has no measured result");
    t::presentMac(format,detail,2,std::nullopt,true,true);
    require(format.getText().contains(t::text("刷新设备")) && !detail.getText().contains("ms"),
            "stale nominal view names refresh action");

    const auto captureClaim=t::estimate({t::Source::wasapiSharedPeriod,44100,128,2,now},2,now);
    const auto outputClaim=t::estimate({t::Source::wasapiSharedPeriod,44100,128,2,now},2,now);
    t::presentWindows(capture,"输入",1,captureClaim,false);
    t::presentWindows(playback,"输出",2,outputClaim,false);
    require(capture.getText().contains(t::text("共享周期")) && capture.getText().contains("2.90 ms") &&
            playback.getText().contains("2.90 ms") &&
            playback.getTooltip().contains("IAudioClient3") && t::measuredUnknown().contains(t::text("未测")),
            "per-direction exact shared observations never imply round trip");
    t::presentWindows(capture,"输入",0,captureClaim,false);
    require(!capture.getText().contains("ms"),"invalid reported channels suppress duration");
    t::presentWindows(playback,"输出",2,std::nullopt,false,96000);
    require(playback.getText().contains("96000") && playback.getText().contains(t::text("未通过核对")) &&
            !playback.getText().contains("ms"),"fresh rejected format explains mismatch without a timing estimate");
    t::presentWindows(playback,"输出",2,std::nullopt,true,96000);
    require(playback.getText().contains(t::text("重新查格式")) &&
            !playback.getText().contains("ms") && !playback.getText().contains("96000"),"expired shared period has an existing inspect action and no number");
    std::cout<<"PASS: unpeered JUCE labels with mocked Mac selection, refresh, verified format and separate Windows periods\n";
} catch (const std::exception& e) {
    std::cerr<<"FAIL: "<<e.what()<<'\n'; return 1;
}
