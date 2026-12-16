#include "core/rack/sends.hpp"
#include <array>
#include <cstdio>
#include <memory>
#include <stdexcept>

namespace {
void need(bool pass,const char* why){if(!pass)throw std::runtime_error(why);}
bool near(float a,float b){return std::abs(a-b)<.0001f;}
}
int main() try {
    using namespace voxgleam::rack;
    auto s=std::make_unique<Sends>();
    for(auto rate:{44100U,48000U}) {
        need(s->prepare(rate,{20,.5f,.6f}),"prepare");
        std::array<float,128> in{},dl{},dr{},rl{},rr{};
        SendLevels stats;
        auto run=[&](bool enable,float delay,float room){
            return s->process(in,dl,dr,rl,rr,enable,delay,room,stats);
        };
        in[0]=.8f;
        need(run(false,1,1)&&!stats.armed&&stats.delay==0&&stats.room==0,"disabled silent");
        need(run(true,1,1)&&stats.armed&&stats.delay==0&&stats.room==0,"no direct wet bleed");
        need(near(in[0],.8f),"dry input unchanged");
        in[0]=0;
        bool roomSeen=false, different=false;
        float firstEcho=0, laterEcho=0;
        unsigned firstFrame=0;
        for(unsigned block=1;block<35;++block) {
            need(run(true,0,0),"tail process");
            for(unsigned i=0;i<128;++i) {
                if(dl[i]!=0) {
                    if(!firstFrame){firstFrame=block*128+i;firstEcho=dl[i];}
                    else laterEcho=std::max(laterEcho,std::abs(dl[i]));
                }
                need(dl[i]==dr[i]&&std::abs(rl[i])<=.8f&&std::abs(rr[i])<=.8f,"bounded wet pair");
                roomSeen=roomSeen||rl[i]!=0||rr[i]!=0;
                different=different||rl[i]!=rr[i];
            }
        }
        need(firstFrame==rate/50&&near(firstEcho,.4f)&&laterEcho>0&&laterEcho<firstEcho,"delay time, no early echo, decay");
        need(roomSeen&&different,"separate stereo room reflections");
        need(run(false,0,0)&&stats.room==0,"disarm clears output");
        for(unsigned i=0;i<40;++i)need(run(true,0,0)&&stats.delay==0&&stats.room==0,"old delay/reverb cannot restart");
        need(!run(true,2,0)&&!stats.armed,"invalid send fails silent");
        need(!s->process(in,dl,dl,rl,rr,true,1,1,stats),"alias rejected");
        need(s->prepare(rate,{750,.65f,.70f}),"absolute ring bound");
    }
    std::puts("PASS rack sends: independent wet-only echo and stereo room, feedback decay, no stale tail on restart, bounds and dry isolation");
    return 0;
} catch(const std::exception& e){std::fprintf(stderr,"%s\n",e.what());return 1;}
