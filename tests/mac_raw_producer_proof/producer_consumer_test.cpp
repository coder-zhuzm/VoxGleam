#include "raw_evidence_writer.hpp"
#include "../mac_completed_raw_handoff/sealed_raw_snapshot.hpp"
#include <cstdlib>
#include <iostream>

namespace rec=voxgleam::recording;
namespace raw=rec::raw_input;
namespace producer=rec::raw_producer_proof;
namespace consumer=rec::completed_raw_handoff;
namespace fs=std::filesystem;
void ck(bool v,unsigned line) { if (!v) {std::cerr<<"fail at "<<line<<'\n';std::exit(1);} }
#define CHECK(...) ck(static_cast<bool>((__VA_ARGS__)),__LINE__)
int main(int argc,char** argv) {
    CHECK(argc==2);
    const auto root=fs::canonical(argv[1]);
    CHECK(::chmod(root.c_str(),0700)==0);
    producer::fd::Fd parent(::open(root.c_str(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC));
    CHECK(parent);
    for (const auto rate:{44100u,48000u}) {
        const std::string name="take-"+std::to_string(rate);
        const std::string staged=".voxgleam-pending-"+name;
        CHECK(::mkdirat(parent.get(),staged.c_str(),0700)==0);
        auto w=producer::Writer::begin(parent.get(),staged,name,17,rate);
        constexpr std::array<char,3> pcm{0,0,32};
        CHECK(w && w->append(pcm));
        const auto e=w->publish({17,raw::Drain::closedAndDrained,raw::Phase::sealed,20,21,true,0});
        CHECK(e);
        const consumer::Scope scope{1,2,17,3};
        auto sealed=consumer::Seal::pin(scope,raw::Drain::closedAndDrained,e->done,
                                       e->rate,e->pcmSha,e->directory.get(),e->readonly.get());
        CHECK(sealed);
        if(rate==44100) {
            unsigned observed{};
            const auto snap=sealed->snapshot(true,[&] {
                ++observed;
                return consumer::Current{scope,true,true};
            });
            CHECK(snap && observed==2 && snap->rate()==rate && snap->frames()==1 &&
                  snap->wavBytes().size()==48 && snap->wavBytes()[46]==32);
        } else {
            // Write no bytes. Same bytes at the old path are still not the
            // object the producer proved and the consumer was given.
            fs::rename(root/name/"raw.wav",root/name/"held.wav");
            fs::copy_file(root/name/"held.wav",root/name/"raw.wav");
            CHECK(!sealed->snapshot(true,[&]{ return consumer::Current{scope,true,true}; }));
        }
    }
    std::cout<<"2 writer-to-snapshot cases passed\n";
}
