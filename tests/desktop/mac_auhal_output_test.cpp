// macOS arm64 SDK. Exercise real callback ABI with local buffers. No HAL
// device scan, no AudioComponent creation, no permission request.
#include "core/playback/mac_auhal_output.hpp"
#include <cstdio>

using namespace voxgleam::playback::mac_output;
struct Mono {
    int count=1,length=128;
    double rate=48000;
    std::array<float,128> data{};
    Mono() { data.fill(.125f); }
    const float* at(int) const noexcept { return data.data(); }
};
int main() {
    Unit unit;
    auto* volatile linkStart=&Unit::start;
    if (!linkStart || unit.running() || !unit.close()) return 1;
    const Endpoint mono{"id-mono",15,"Mono",{},{1},Transport::usb,48000};
    Lease session;
    auto key=session.prepare(mono,Snapshot{true,{mono}},std::make_shared<const Mono>());
    if (!key) return 2;
    void* tag=reinterpret_cast<void*>(key);
    std::array<float,16> samples{};
    AudioBufferList data{};
    data.mNumberBuffers=1;
    data.mBuffers[0]={1,static_cast<UInt32>(sizeof(samples)),samples.data()};
    AudioUnitRenderActionFlags flags{};
    if (Unit::render(tag,&flags,nullptr,0,16,&data)!=noErr || samples[0]) return 3;
    session.player.setPlaying(true);
    if (Unit::render(tag,&flags,nullptr,0,16,&data)!=noErr || samples[0]!=.125f) return 4;
    data.mBuffers[0].mDataByteSize=3;
    if (Unit::render(tag,&flags,nullptr,0,16,&data)==noErr || !session.lost() ||
        !(flags & kAudioUnitRenderAction_OutputIsSilence)) return 5;
    data.mBuffers[0].mDataByteSize=sizeof(samples);
    if (Unit::render(tag,&flags,nullptr,0,16,&data)!=noErr || samples[0]) return 6;
    if (!session.retire()) return 7;
    std::puts("PASS native AUHAL callback ABI: paused, explicit play, malformed bytes revoke, "
              "late callback silenced. Linked only; no device opened.");
}
