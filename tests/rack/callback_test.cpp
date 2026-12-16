#include "core/rack/callback.hpp"
#include <array>
#include <cstdio>
#include <stdexcept>
#include <thread>

namespace {
void require(bool ok,const char* what){if(!ok)throw std::runtime_error(what);}
}
int main() try {
    using namespace voxgleam::rack;
    CallbackBridge bridge;
    CallbackControls c;c.mix.armed=true;
    std::array<float,128> src{},l{},r{};
    const Inputs in{src,{},{}};
    const Output out{l,r};
    int advanced=0;
    auto action=[&](const CallbackControls& current) noexcept {
        ++advanced;
        l.fill(current.mix.mic.gain);
        r.fill(current.mix.mic.gain);
        return Result{Status::ok,{}};
    };
    require(bridge.render(1,in,out,action).status==Status::stopped&&advanced==0,"initially disarmed");
    bridge.armQuiescent(10,c);
    require(bridge.render(10,in,out,action).status==Status::ok&&l.back()==1,"explicit token");
    for(unsigned i=0;i<15;++i) {c.mix.mic.gain=float(i);require(bridge.publish(10,c),"queue capacity");}
    require(!bridge.publish(10,c),"full queue rejects without blocking");
    require(bridge.render(10,in,out,action).status==Status::ok&&l[0]==14,"pending latest controls at block boundary");
    require(bridge.render(10,in,out,[&](const CallbackControls& snapshot) noexcept {
        const auto ar=action(snapshot); bridge.disarm(); return ar;
    }).status==Status::stopped && l.front()==0 && r.back()==0,"mid-block disconnect suppresses output before return");
    require(!bridge.publish(10,c),"stale publisher rejected");
    bridge.armQuiescent(10,c);
    require(bridge.render(10,in,out,action).status==Status::stopped,"cannot rearm with stale token");
    bridge.armQuiescent(11,c);
    require(bridge.render(11,in,out,[&](const CallbackControls&) noexcept {
        l.fill(1); r.fill(1);
        return Result{Status::invalidBuffers,{}};
    }).status==Status::invalidBuffers && l[0]==0 && r[127]==0,"renderer failure trips interlock");
    require(!bridge.publish(11,c),"failed render revokes output");
    bridge.armQuiescent(12,c);
    require(!bridge.revoke(11)&&bridge.render(12,in,out,action).status==Status::ok,"old device fault cannot cut newer route");
    require(bridge.render(12,in,{src,r},action).status==Status::invalidBuffers&&
            bridge.render(12,in,out,action).status==Status::stopped,"bad buffer revokes route, no source write");
    CallbackControls first; first.mix.mic.gain=0; first.mix.backing.gain=10000;
    bridge.armQuiescent(13,first);
    std::jthread producer([&] {
        CallbackControls s;
        for(unsigned i=1;i<=5000;++i){
            s.mix.mic.gain=float(i);
            s.mix.backing.gain=10000.f-float(i);
            while(!bridge.publish(13,s))std::this_thread::yield();
        }
    });
    float last=0; bool coherent=true;
    while(last<5000.f) {
        const auto block=bridge.render(13,in,out,[&](const CallbackControls& s) noexcept {
            coherent=coherent&&s.mix.mic.gain+s.mix.backing.gain==10000.f&&s.mix.mic.gain>=last;
            last=s.mix.mic.gain;
            return Result{Status::ok,{}};
        });
        coherent=coherent&&block.status==Status::ok;
        std::this_thread::yield();
    }
    producer.join();
    require(coherent,"5000 cross-thread snapshots stable and ordered");
    Engine engine;
    const DeviceRoute route{100,10,20,48000,128,0};
    require(engine.select(route),"select native-shaped fake device");
    const Id id=engine.confirm(route,true);
    require(engine.start(id,{route,1,2,true}),"match endpoints before processing");
    CallbackBridge real;
    CallbackControls nominal; nominal.mix.armed=true;
    real.armQuiescent(id,nominal);
    src.fill(.15f);
    real.process(engine,id,in,out);
    require(real.process(engine,id,in,out).status==Status::ok&&std::abs(l.back()-.15f)<.0001f&&l==r,
            "real portable engine renders central mic through callback");
    require(real.revoke(id)&&real.process(engine,id,in,out).status==Status::stopped&&l.back()==0&&r.front()==0,
            "revocation clears output from the real engine");
    std::puts("PASS callback bridge: bounded mailbox, no stale rearm, mid-block fail-silence and 5000 coherent cross-thread updates");
    return 0;
} catch(const std::exception& e){std::fprintf(stderr,"%s\n",e.what());return 1;}
