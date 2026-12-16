#include "core/rack/coreaudio_hal_block.hpp"
#include <array>
#include <cstdio>
#include <stdexcept>
#include <thread>

namespace {
using namespace voxgleam::rack;
using namespace voxgleam::rack::core_audio;
void require(bool ok,const char* why) { if(!ok) throw std::runtime_error(why); }

struct Receiver final : CycleReceiver {
    Disposition cycle(Cycle cycle) noexcept override {
        ++calls;
        requireShape=cycle.device==37 && cycle.sampleTimesValid && cycle.inputSampleTime==128 &&
            cycle.outputSampleTime==256 && cycle.input.size() && cycle.output.size();
        if (!requireShape) return Disposition::discard;
        for(const auto& out:cycle.output) std::fill(out.samples.begin(),out.samples.end(),.2f);
        return Disposition::written;
    }
    void fault(RouteFault why) noexcept override { lastFault=why; ++faults; }
    unsigned calls{},faults{};
    RouteFault lastFault=RouteFault::none;
    bool requireShape{};
};
void buffers(Layout layout) {
    const IoFormat format{48000,128,2,layout,true};
    const bool planar=layout==Layout::planarFloat32;
    const auto count=planar?2U:1U;
    const auto oneChannelBytes=128U*static_cast<unsigned>(sizeof(float));
    std::array<float,256> a{},b{},o{},p{};
    a.fill(.4f);b.fill(.7f);
    std::array<HalBuffer,2> in{{{a.data(),oneChannelBytes*(planar?1U:2U),planar?1U:2U},
                               {b.data(),oneChannelBytes,1}}};
    std::array<HalBuffer,2> out{{{o.data(),oneChannelBytes*(planar?1U:2U),planar?1U:2U},
                                {p.data(),oneChannelBytes,1}}};
    Receiver receiver;
    const auto deliver=[&] {
        return deliverHalBlock(receiver,37,format,format,std::span(in).first(count),
                               std::span(out).first(count),{128,256,true});
    };
    require(deliver()==Disposition::written && receiver.calls==1 && receiver.requireShape &&
            o[127]==.2f && (planar?p[127]:o[255])==.2f,"native layout forwarded");
    const auto inBefore=a;
    const auto bad=[&](auto& at,auto altered) {
        const auto prior=at;
        at=altered;
        o.fill(.99f);p.fill(.99f);
        require(deliver()==Disposition::discard && receiver.calls==1 &&
            receiver.lastFault==RouteFault::changed && o[0]==.99f && p[0]==.99f && a==inBefore,
            "invalid native descriptor left untouched");
        at=prior;
    };
    auto fault=in[0]; fault.data=nullptr; bad(in[0],fault);
    fault=in[0]; --fault.bytes; bad(in[0],fault);
    fault=in[0]; ++fault.channels; bad(in[0],fault);
    fault=out[0]; fault.data=reinterpret_cast<std::byte*>(o.data())+1; bad(out[0],fault);
    fault=out[0]; fault.bytes=1U<<26; bad(out[0],fault);
    require(receiver.faults==5,"all descriptor faults signaled");
    require(deliverHalBlock(receiver,37,format,format,{},std::span(out).first(count),{})==Disposition::discard &&
        receiver.calls==1,"empty capture deliberately fails closed");
}
void drain() {
    HalCallbackGate g;
    std::atomic_bool entered{false},release{false},ok{false};
    std::jthread callback([&] {
        if (!g.enter()) return;
        entered.store(true,std::memory_order_release);
        while (!release.load(std::memory_order_acquire)) std::this_thread::yield();
        g.leave();
        ok.store(true,std::memory_order_release);
    });
    while (!entered.load(std::memory_order_acquire)) std::this_thread::yield();
    g.shut();
    const bool blocked=g.isShut() && !g.drained() && !g.enter();
    release.store(true,std::memory_order_release);
    callback.join();
    require(blocked && ok.load() && g.drained(),"cannot acknowledge until in-flight callback leaves");
    for(int i=0;i<64;++i) require(!g.enter(),"late callbacks permanently rejected");
    require(g.drained(),"refused callbacks do not hold a lease");
}
}
int main() try {
    buffers(Layout::planarFloat32);
    buffers(Layout::interleavedFloat32);
    drain();
    std::puts("PASS HAL buffer descriptors and callback detach, no OS access");
    return 0;
} catch(const std::exception& e) {std::fprintf(stderr,"%s\n",e.what());return 1;}
