#include "core/rack/device_block.hpp"
#include <array>
#include <cstdio>
#include <stdexcept>

namespace {
void check(bool pass,const char* why){if(!pass)throw std::runtime_error(why);}
bool near(float a,float b){return std::abs(a-b)<.0001f;}
}
int main() try {
    using namespace voxgleam::rack;
    for (const unsigned n:{128U,256U}) {
        Engine engine; CallbackBridge bridge;
        DeviceBlock native(1,n);
        DeviceRoute route{1,10,20,48000,n,1};
        const auto open=[&]{
            check(engine.select(route),"route");
            const auto token=engine.confirm(route,true);
            check(engine.start(token,{route,2,2,true}),"authoritative start");
            CallbackControls controls; controls.mix.armed=true;
            bridge.armQuiescent(token,controls);
            return token;
        };
        auto token=open();
        std::array<float,256> unused,selected,backL,backR,left,right;
        unused.fill(.9f);selected.fill(.2f);backL.fill(.05f);backR.fill(-.02f);
        std::array<const float*,2> in{unused.data(),selected.data()};
        std::array<float*,2> out{left.data(),right.data()};
        const auto run=[&](unsigned frames) {
             return native.process(bridge,engine,token,in,out,frames,std::span(backL).first(frames),std::span(backR).first(frames));
        };
        run(n);
        check(run(n).status==Status::ok&&near(left[n-1],.25f)&&near(right[n-1],.18f),"explicit physical mono channel, not first or downmix");
        const auto old=token;
        token=open();
        std::array<const float*,2> absent{unused.data(),nullptr};
        check(native.process(bridge,engine,old,absent,out,n).status==Status::invalidBuffers&&left[0]==0,
              "late malformed block has no sound");
        run(n);
        check(run(n).status==Status::ok&&near(left[n-1],.25f),"late invalid token cannot revoke new route");
        check(run(n-1).status==Status::invalidBuffers&&left[0]==0&&right[n-2]==0,"unexpected block length fail-silent");
        check(run(n).status==Status::stopped,"no accidental resume at next valid block");
        token=open();
        std::array<float*,2> aliases{unused.data(),right.data()};
        check(native.process(bridge,engine,token,in,aliases,n).status==Status::invalidBuffers&&near(unused[0],.9f),"no output overwrites even unused capture");
        check(run(n).status==Status::stopped,"alias closes lease");
        token=open();
        check(native.process(bridge,engine,token,absent,out,n).status==Status::invalidBuffers&&left[0]==0&&right[n-1]==0,
              "missing selected microphone does not fall back");
    }
    std::puts("PASS device block: physical mono slot mapping, stale token isolation, invalid size or absent source silence, capture memory untouched");
    return 0;
} catch(const std::exception& e) {std::fprintf(stderr,"%s\n",e.what()); return 1;}
