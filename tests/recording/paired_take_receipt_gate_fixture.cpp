// SPDX-License-Identifier: MIT
#include "core/recording/paired_take_receipt_gate.hpp"
#include <cstdlib>
#include <iostream>
#include <stdexcept>

namespace g=voxgleam::recording::paired_take_receipt_gate;
namespace r=g::receipt;
namespace {
unsigned checks;
void check(bool success,const char* msg) {
    if(!success) {std::cerr<<"FAIL "<<msg<<'\n';std::exit(1);}++checks;
}
template<std::size_t N> std::array<std::uint8_t,N> bytes(unsigned n) {
    std::array<std::uint8_t,N> b{};
    for(auto& x:b) x=static_cast<std::uint8_t>(n++);
    return b;
}
g::Object native(unsigned id,unsigned birth) {
    return {bytes<16>(128),bytes<16>(id),bytes<16>(birth)};
}
}

int main() {
    const r::Fields original{bytes<16>(1),bytes<16>(32),1,48000,4011,48000*181,
                            bytes<32>(53),bytes<32>(80)};
    const g::Objects originals{native(200,71),native(10,72),native(54,73)};
    const g::Scope view{original.project,81,24,108};
    const g::Registration registered{original,originals,408};
    const g::Selection selected{view,originals,203,true,true,true};
    const g::Observed trusted{view,registered,selected};
    const g::Verified verified{{view,selected.handoff,originals},
          {48000,original.frames,original.rawPcm,1},{48000,original.frames,original.wetPcm,2}};
    const auto parse=[](const r::Fields& fields) {
        const auto b=r::encode(fields);check(bool(b),"encode fixture claim");
        auto p=r::parse(*b);check(p.claim.has_value(),"parse fixture claim");return *p.claim;
    };
    const auto claim=parse(original);
    auto open=[&](const g::Observed& now){return g::Gate::begin(claim,view,now);};
    int installed=0,lastObserve=0;
    auto install=[&](const r::Fields& checked) {
        check(checked==original,"installed independent registration");
        ++installed;
    };
    auto observe=[&] {++lastObserve;return trusted;};
    auto gate=open(trusted);
    check(gate && gate->selected()==verified.selection,"exact choice correlation");
    auto moved=std::move(*gate);
    check(!gate->selected() && std::move(*gate).finish(verified,observe,install)==g::Status::stale,
          "moved-from ticket cannot authorize");
    check(std::move(moved).finish(verified,observe,install)==g::Status::approved && installed==1 &&
          lastObserve==1,"one serialized adoption");
    check(!moved.selected() && std::move(moved).finish(verified,observe,install)==g::Status::stale &&
          installed==1 && lastObserve==1,"success spends ticket");

    auto different=original;
    different.take=bytes<16>(130);
    check(!g::Gate::begin(parse(different),view,trusted),"bit-identical PCM, wrong take key");
    auto wrongRegistration=trusted;
    wrongRegistration.registration->sealed=different;
    check(!open(wrongRegistration),"wrong enrolled take with identical PCM");
    different=original;different.project=bytes<16>(190);
    check(!g::Gate::begin(parse(different),view,trusted),"wrong claim project");
    wrongRegistration.registration->sealed=different;
    check(!g::Gate::begin(parse(different),view,wrongRegistration),"claim and enrollment both wrong project");
    different=original;++different.incarnation;
    check(!g::Gate::begin(parse(different),view,trusted),"same persistent key, wrong incarnation");

    for(unsigned i=0;i<14;++i) {
        auto x=trusted;
        switch(i) {
            case 0: x.registration.reset();break;
            case 1: x.selection.reset();break;
            case 2: x.selection->explicitComplete=false;break;
            case 3: x.selection->rawReadOnly=false;break;
            case 4: x.selection->wetReadOnly=false;break;
            case 5: ++x.scope.chooser;break;
            case 6: ++x.selection->scope.chooser;break;
            case 7: x.selection->handoff=0;break;
            case 8: x.registration->observation=0;break;
            case 9: x.selection->objects.raw=native(4,17);break;
            case 10: x.selection->objects.wet.incarnation=bytes<16>(110);break;
            case 11: x.selection->objects.wet=x.selection->objects.raw;x.registration->objects=x.selection->objects;break;
            case 12: x.selection->objects.raw.incarnation={};x.registration->objects=x.selection->objects;break;
            case 13: x.selection->objects.wet.volume=bytes<16>(121);x.registration->objects=x.selection->objects;break;
        }
        check(!open(x),"refuse missing authority, implicit choice or wrong native object");
    }

    for(unsigned i=0;i<9;++i) {
        auto x=verified;
        switch(i) {
            case 0: ++x.selection.scope.owner;break;
            case 1: ++x.selection.handoff;break;
            case 2: x.selection.objects.group=native(15,19);break;
            case 3: x.selection.objects.wet=native(24,40);break;
            case 4: x.raw.channels=2;break;
            case 5: x.wet.rate=44100;break;
            case 6: --x.wet.frames;break;
            case 7: x.raw.pcm[0]^=1;break;
            case 8: std::swap(x.raw.pcm,x.wet.pcm);break;
        }
        auto attempt=open(trusted);
        check(std::move(*attempt).finish(x,observe,install)==g::Status::sourceMismatch &&
              installed==1 && lastObserve==1,"refuse wrong verified work/role/geometry/bytes");
        check(std::move(*attempt).finish(verified,observe,install)==g::Status::stale,"failure spends ticket");
    }
    for(unsigned i=0;i<8;++i) {
        auto attempt=open(trusted);
        const auto status=std::move(*attempt).finish(verified,[&]{
            auto now=trusted;
            switch(i) {
                case 0: ++now.scope.owner;break;
                case 1: ++now.scope.chooser;break;
                case 2: ++now.scope.catalog;break;
                case 3: now.registration.reset();break;
                case 4: ++now.registration->observation;break;
                case 5: now.selection.reset();break;
                case 6: now.selection->objects.raw=native(40,97);break;
                case 7: now.registration->sealed.wetPcm[0]^=1;break;
            }
            return now;
        },install);
        check(status==g::Status::stale && installed==1,"late owner, file, chooser or catalog invalidation");
    }
    auto cancelling=open(trusted);
    std::stop_source stop;
    check(std::move(*cancelling).finish(verified,[&]{stop.request_stop();return trusted;},
          install,stop.get_token())==g::Status::cancelled && installed==1,"cancel before adoption");
    auto early=open(trusted);
    check(std::move(*early).finish(verified,observe,install,stop.get_token())==g::Status::cancelled &&
          installed==1 && lastObserve==1,"pre-cancel doesn't consult the owner");
    auto exception=open(trusted);
    check(std::move(*exception).finish(verified,[]() -> g::Observed {throw std::runtime_error("fixture");},
          install)==g::Status::interrupted && installed==1,"owner interruption isn't approval");
    auto retiring=open(trusted);
    check(std::move(*retiring).finish(verified,[&]{
        retiring.reset();auto now=trusted; ++now.scope.owner;return now;
    },install)==g::Status::stale && installed==1,"observer can retire owner without use-after-lifetime");
    std::cout<<"paired receipt gate fixture: "<<checks<<" checks passed\n";
}
