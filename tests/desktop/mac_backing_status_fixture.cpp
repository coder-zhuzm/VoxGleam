// Isolated JUCE component proof. No Core Audio API, chooser, capture or
// render endpoint is opened; the core replacement fixture verifies receipts.
#include "apps/desktop/mac_backing_strip.hpp"
#include <cstdio>
#include <stdexcept>

namespace {
using Strip=desktop::MacBackingStrip;
using Stage=Strip::Workflow::Preparation;
using voxgleam::rack::BackingPreview;
using juce::String;

std::shared_ptr<const BackingPreview> file(const char* leaf) {
    auto p=std::make_shared<BackingPreview>();
    p->source=std::filesystem::path("not-a-disclosed-parent")/leaf;
    return p;
}
void require(bool ok,const char* what) { if(!ok) throw std::runtime_error(what); }
}

int main() try {
    const juce::ScopedJuceInitialiser_GUI init;
    Strip strip;
    strip.setSize(640,60);
    auto* label=dynamic_cast<juce::Label*>(strip.findChildWithID("mac.backing.status"));
    auto* play=strip.findChildWithID("mac.backing.play");
    auto* prepare=strip.findChildWithID("mac.backing.prepare");
    require(label&&play&&prepare,"controls");
    const auto a=file("voice-a.wav"),b=file("voice-b.wav"),c=file("only.aiff");
    strip.selection(b);
    const auto shown=[&](const char* want) {
        const auto msg=label->getText();
        return msg.contains(String::fromUTF8(want)) && !msg.contains("not-a-disclosed-parent") &&
               label->getDescription()==msg && label->getTooltip()==msg;
    };

    Strip::Workflow::View v{};
    v.state={{1,48000},{},4096};
    v.mounted=a;
    strip.show(v,true);
    require(shown("已加载：voice-a.wav") && shown("待准备：voice-b.wav") && play->isEnabled(),
            "selected file cannot be credited with mounted audio");

    v.loading=true;
    v.target=b;
    v.preparation=Stage::reading;
    v.state.transport.stopPending=true;
    strip.show(v,true);
    require(shown("正在读取：voice-b.wav") && shown("已加载：voice-a.wav") &&
            shown("正在停止") && !play->isEnabled(),"read and pending stop");
    v.preparation=Stage::waitingStop;
    strip.show(v,true);
    require(shown("等待旧伴奏停止") && !play->isEnabled(),"real stop wait");
    v.preparation=Stage::retiring;
    v.mounted.reset();
    v.state.totalFrames=0;
    v.state.transport.retiring=true;
    strip.show(v,true);
    require(shown("等待旧伴奏释放") && !play->isEnabled() && !prepare->isEnabled(),
            "real retirement wait");

    v={{{1,48000},{},0},false,true,Stage::rejected,{},b};
    strip.show(v,true);
    require(shown("未换入：voice-b.wav") && shown("当前没有可播伴奏") &&
            !shown("保留") && !play->isEnabled(),"failure does not invent a retained file");
    v.state.totalFrames=4096;
    strip.show(v,true);
    require(shown("当前伴奏来源未确认") && !shown("保留") && !play->isEnabled(),
            "uncorrelated loaded state is not presented or played as a known file");
    v.mounted=a;
    strip.show(v,true);
    require(shown("未换入：voice-b.wav") && shown("保留：voice-a.wav") &&
            shown("已停止，手动播放") && play->isEnabled(),"actual cached file retained");
    v.state.transport.callbackPlaying=true;
    strip.show(v,true);
    require(shown("正在播放") && !shown("已停止"),"stop refusal reports actual callback state");
    strip.show(v,false);
    require(shown("请先确认同设备耳返") && !shown("voice-a.wav") && !play->isEnabled(),
            "revoked authority cannot retain prior identity in the display");

    v={{{2,48000},{},3072},false,false,Stage::idle,b,{}};
    strip.show(v,true);
    require(shown("已加载：voice-b.wav") && shown("手动播放") && play->isEnabled(),
            "new committed asset starts in stopped state");
    strip.selection(c);
    strip.show(v,true);
    require(shown("已加载：voice-b.wav") && shown("仅预览：only.aiff") &&
            !prepare->isEnabled(),"preview-only selection does not claim active file");
    std::puts("PASS JUCE: distinct prepared/mounted names, exact waits, retained failure, revoked lease, no path disclosure");
    return 0;
} catch(const std::exception& e) {
    std::fprintf(stderr,"%s\n",e.what());
    return 1;
}
