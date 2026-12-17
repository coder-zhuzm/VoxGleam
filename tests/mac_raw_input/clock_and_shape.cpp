#include "core/recording/mac_raw_input.hpp"
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>

namespace rec=voxgleam::recording;
namespace raw=rec::raw_input;
namespace mac=rec::mac_raw;
namespace fs=std::filesystem;
int main() try {
    const auto check=[](bool yes,const char* label){if(!yes) throw std::runtime_error(label);};
    struct Temp {
        fs::path path;
        ~Temp() {if(!path.empty()) {std::error_code e; fs::remove_all(path,e);}}
    } t;
    auto target=fs::canonical(fs::temp_directory_path())/("vg-mac-input-shape-"+std::to_string(std::random_device{}()));
    check(fs::create_directory(target),"unique output dir");
    t.path=std::move(target);
    constexpr raw::Choice input{12,2,3,48000,2,1};
    constexpr raw::Observation good{input,true,true,true};
    const std::array<float,3> unwanted{0.f,0.f,0.f};
    const std::array<float,3> chosen{.5f,-.5f,.5f};
    const std::array<mac::Lane,2> b{{{unwanted.data(),12,1},{chosen.data(),12,1}}};
    const double frame=double((std::uint64_t{1}<<40)+70);
    raw::Take take;
    const auto open=[&](const char* name) {
        const auto id=take.reserve(input,good,true);
        check(id && take.prepared(id,good) && take.start(id,t.path/name,good),"open pure recorder");
        return id;
    };
    const auto id=open("passed");
    check(mac::deliver(take,id,input,b,3,frame,true)==raw::Feed::queued &&
          mac::deliver(take,id,input,b,3,frame+3,true)==raw::Feed::queued &&
          take.stop(id) &&
          mac::deliver(take,id,input,b,3,frame+6,true)==raw::Feed::stopBoundary,
          "authoritative sampleTime and exact shape");
    check(!take.close(id,raw::Drain::unknown) && !fs::exists(t.path/"passed"),"premature file publication");
    const auto done=take.close(id,raw::Drain::closedAndDrained);
    check(done && done->writer.status==rec::TakeStatus::published && done->writer.frames==6 &&
          done->firstFrame==std::uint64_t(frame) && done->endFrame==std::uint64_t(frame+6),"PCM interval");
    std::ifstream wav(t.path/"passed"/"raw.wav",std::ios::binary);
    const std::vector<unsigned char> bytes{std::istreambuf_iterator<char>{wav},{}};
    check(bytes.size()==62 && bytes[22]==1 && bytes[24]==0x80 && bytes[25]==0xBB && bytes[34]==24 &&
          bytes[44]==0 && bytes[45]==0 && bytes[46]==0x40 && bytes[49]==0xC0 &&
          bytes[52]==0x40 && bytes[55]==0x40,"48k mono exact samples from selected channel");
    const auto abort=[&](auto inject,rec::TakeStatus status) {
        const auto retry=open("rejected");
        check(mac::deliver(take,id,input,b,3,frame,true)==raw::Feed::ignored,"late previous lease");
        inject(retry);
        const auto fail=take.close(retry,raw::Drain::closedAndDrained);
        check(fail && fail->writer.status==status && !fs::exists(t.path/"rejected"),"bad receipt");
    };
    for(double value:{-1.,frame+.5,9007199254740992.,std::numeric_limits<double>::infinity(),
                     std::numeric_limits<double>::quiet_NaN()}) {
        abort([&](raw::Id l) {check(mac::deliver(take,l,input,b,3,value,true)==raw::Feed::rejected,"invalid double time");},
              rec::TakeStatus::frameGap);
    }
    abort([&](raw::Id l) {check(mac::deliver(take,l,input,b,3,frame,false)==raw::Feed::rejected,"absent time flag");},
          rec::TakeStatus::frameGap);
    abort([&](raw::Id l) {
        check(mac::deliver(take,l,input,b,3,frame,true,true)==raw::Feed::rejected,"discontinuous progress");
    },rec::TakeStatus::frameGap);
    for(auto invalid:std::array{mac::Lane{nullptr,12,1},mac::Lane{chosen.data(),8,1},
                                mac::Lane{chosen.data(),12,2},
                                mac::Lane{reinterpret_cast<const unsigned char*>(chosen.data())+1,12,1}}) {
        abort([&](raw::Id l) {auto bad=b; bad[1]=invalid;
            check(mac::deliver(take,l,input,bad,3,frame,true)==raw::Feed::rejected,"bad lane");},
              rec::TakeStatus::invalidBlock);
    }
    abort([&](raw::Id l) {check(mac::deliver(take,l,input,b,4096,frame,true)==raw::Feed::rejected,"unbounded block");},
          rec::TakeStatus::invalidBlock);
    abort([&](raw::Id l) {
        check(mac::deliver(take,l,input,b,3,frame,true)==raw::Feed::queued,
              "buffer before stop");
        check(take.stop(l) && mac::deliver(take,l,input,b,3,frame+3,true)==raw::Feed::stopBoundary,
              "stop must have been sealed");
        take.revoke(l); // exact pending native lease's permission/device invalidation
    },rec::TakeStatus::cancelled);
    constexpr mac::InputDataSource builtIn{true,0}, jack{true,3}, absent{};
    static_assert(builtIn!=absent && jack!=builtIn);
    const auto seal=[&](raw::Id lease) {
        check(mac::deliver(take,lease,input,b,3,frame,true)==raw::Feed::queued &&
              take.stop(lease) &&
              mac::deliver(take,lease,input,b,3,frame+3,true)==raw::Feed::stopBoundary,
              "seed sealed source-change test");
    };
    mac::InputSourceWatch old;
    abort([&](raw::Id l) {
        seal(l);
        old.changed(take,l); // same UID and shape; source changed and changed back before a poll
        old.recheck(take,l,builtIn,builtIn);
        check(old.drain(),"drain after event");
    },rec::TakeStatus::cancelled);
    abort([&](raw::Id l) {
        mac::InputSourceWatch source;
        seal(l);
        source.recheck(take,l,builtIn,jack);
        check(source.drain(),"drain after changed final selection");
    },rec::TakeStatus::cancelled);
    abort([&](raw::Id l) {
        mac::InputSourceWatch source;
        seal(l);
        source.recheck(take,l,builtIn,std::nullopt);
        check(source.drain(),"drain after unreadable control");
    },rec::TakeStatus::cancelled);
    abort([&](raw::Id l) {
        mac::InputSourceWatch source;
        seal(l);
        source.recheck(take,l,absent,jack);
    },rec::TakeStatus::cancelled);
    const auto unchanged=open("unchanged");
    seal(unchanged);
    old.changed(take,unchanged); // retired listener cannot touch a newer registration
    mac::InputSourceWatch optional;
    optional.recheck(take,unchanged,absent,absent);
    check(optional.drain(),"no device-wide source property");
    const auto valid=take.close(unchanged,raw::Drain::closedAndDrained);
    check(valid && valid->writer.status==rec::TakeStatus::published,
          "no source change or eligible optional property must not block save");
    std::cout<<"PASS Mac input: shape, PCM24, sticky change-and-return, mismatched/unreadable source, "
               "new control, retired event and absence compatibility\n";
    return 0;
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
