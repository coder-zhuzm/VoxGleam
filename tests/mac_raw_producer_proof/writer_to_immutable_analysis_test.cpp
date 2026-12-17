#include "raw_evidence_writer.hpp"
#include "../mac_completed_raw_handoff/sealed_raw_snapshot.hpp"
#include "core/use_case/pcm24_snapshot.hpp"
#include "core/analysis/analyze.hpp"
#include <cstdlib>
#include <iostream>

namespace rec=voxgleam::recording;
namespace producer=rec::raw_producer_proof;
namespace seal=rec::completed_raw_handoff;
namespace raw=rec::raw_input;
namespace fs=std::filesystem;
using voxgleam::app::Pcm24Snapshot;

void ck(bool value,unsigned line) {
    if(!value) { std::cerr<<"failure at "<<line<<'\n'; std::exit(EXIT_FAILURE); }
}
#define CHECK(...) ck(static_cast<bool>((__VA_ARGS__)),__LINE__)

// Fixture bridge only: the source builder makes a private owned copy while the
// sealed transfer exists (at most 2 * 25,920,044 packed bytes). Transfer is
// destroyed before returning the owner and before any float decode. A future
// streaming bridge must preserve both identity checks and the PCM digest.
template<class Observe>
Pcm24Snapshot::Owner bridge(seal::Seal& pinned,bool pressed,const seal::Scope& initial,
                            Observe observe,std::stop_token stop={}) {
    const auto transfer=pinned.snapshot(pressed,observe,stop);
    if(!transfer) return {};
    const auto span=transfer->wavBytes();
    Pcm24Snapshot::Builder builder(span.size(),stop);
    builder.append({reinterpret_cast<const unsigned char*>(span.data()),span.size()},stop);
    auto owner=std::move(builder).seal(stop);
    const auto current=observe();
    if(stop.stop_requested() || current.scope!=initial ||
       !current.inputAndWriterDrained || !current.analysisCanAccept) return {};
    return owner;
}

int main(int argc,char** argv) {
    CHECK(argc==2);
    const auto root=fs::canonical(argv[1]);
    CHECK(fs::is_empty(root) && ::chmod(root.c_str(),0700)==0);
    producer::fd::Fd parent(::open(root.c_str(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC));
    CHECK(parent);
    const seal::Scope scope{1,2,17,3};
    auto take=[&](const std::string& name,unsigned rate) {
        const auto staged=".voxgleam-pending-"+name;
        CHECK(::mkdirat(parent.get(),staged.c_str(),0700)==0);
        auto writer=producer::Writer::begin(parent.get(),staged,name,17,rate);
        constexpr std::array<char,9> pcm{0,0,64,0,0,-128,-1,-1,127};
        CHECK(writer && writer->append(pcm));
        auto evidence=writer->publish({17,raw::Drain::closedAndDrained,raw::Phase::sealed,20,23,true,0});
        CHECK(evidence);
        auto pinned=seal::Seal::pin(scope,raw::Drain::closedAndDrained,evidence->done,
                                    evidence->rate,evidence->pcmSha,evidence->directory.get(),
                                    evidence->readonly.get());
        CHECK(pinned);
        // Evidence dies here; Seal holds independently retained original descriptors.
        return pinned;
    };
    for(const auto rate:{44100u,48000u}) {
        auto pinned=take("decoded-"+std::to_string(rate),rate);
        unsigned reads{};
        const auto current=[&] { ++reads; return seal::Current{scope,true,true}; };
        CHECK(!bridge(*pinned,false,scope,current) && reads==0);
        auto source=bridge(*pinned,true,scope,current);
        CHECK(source && reads==3 && source->revision().sampleRate==rate &&
              source->revision().totalFrames==3 && source->revision().packedBytes==54);
        CHECK(source->decode({0,3}).samples==std::vector<float>{.5f,-1.f,8388607.f/8388608.f});
        CHECK(!bridge(*pinned,true,scope,current) && reads==3);
    }
    for(const auto staleAt:{1u,2u,3u}) {
        auto pinned=take("stale-"+std::to_string(staleAt),48000);
        unsigned reads{};
        CHECK(!bridge(*pinned,true,scope,[&] {
            auto current=scope;
            if(++reads>=staleAt) ++current.analysisContext;
            return seal::Current{current,true,true};
        }) && reads==staleAt);
        CHECK(!bridge(*pinned,true,scope,[&] { return seal::Current{scope,true,true}; }));
    }
    auto swapped=take("swapped",48000);
    unsigned reads{};
    CHECK(!bridge(*swapped,true,scope,[&] {
        if(++reads==2) {
            const auto dir=root/"swapped";
            fs::rename(dir/"raw.wav",dir/"held.wav");
            fs::copy_file(dir/"held.wav",dir/"raw.wav");
        }
        return seal::Current{scope,true,true};
    }) && reads==2);
    CHECK(!bridge(*swapped,true,scope,[&] { return seal::Current{scope,true,true}; }));
    constexpr unsigned longRate=48000, total=10*longRate;
    constexpr const char* longStaging=".voxgleam-pending-long";
    CHECK(::mkdirat(parent.get(),longStaging,0700)==0);
    auto longWriter=producer::Writer::begin(parent.get(),longStaging,"long",17,longRate);
    CHECK(longWriter);
    std::array<char,3072> block{};
    for(unsigned start=0;start<total;) {
        const auto count=std::min(1024u,total-start);
        for(unsigned j=0;j<count;++j) {
            const auto i=start+j;
            // Deterministic amplitude-varying 100/200 Hz triangles with silent guards.
            const auto period=(i/(longRate/2))%2==0 ? 480u : 240u;
            const auto phase=i%period;
            const int triangle=static_cast<int>(2*std::min(phase,period-phase)*256);
            const auto value=i>=longRate && i<9*longRate
                ? (triangle-static_cast<int>(period*128))*(5+static_cast<int>((i/4000)%4)) : 0;
            const auto packed=static_cast<std::uint32_t>(value);
            for(unsigned byte=0;byte<3;++byte)
                block[3*j+byte]=std::bit_cast<char>(static_cast<unsigned char>(packed>>(8*byte)));
        }
        CHECK(longWriter->append(std::span<const char>(block.data(),3*count)));
        start+=count;
    }
    auto longEvidence=longWriter->publish({17,raw::Drain::closedAndDrained,raw::Phase::sealed,20,20+total,true,0});
    CHECK(longEvidence);
    auto longSeal=seal::Seal::pin(scope,raw::Drain::closedAndDrained,longEvidence->done,
                                 longEvidence->rate,longEvidence->pcmSha,longEvidence->directory.get(),
                                 longEvidence->readonly.get());
    CHECK(longSeal);
    const auto source=bridge(*longSeal,true,scope,[&] { return seal::Current{scope,true,true}; });
    CHECK(source);
    longSeal.reset();
    longEvidence.reset();
    longWriter.reset();
    const auto rawPath=root/"long"/"raw.wav", movedPath=root/"long"/"not-the-raw-path.wav";
    const auto stamp=fs::last_write_time(rawPath);
    fs::rename(rawPath,movedPath); // current name is unavailable to the decoder and analysis
    const auto excerpt=source->decode({longRate,8*longRate});
    CHECK(excerpt.samples.size()==8*longRate && excerpt.samples[0]==-0.03662109375f);
    const auto analyzed=voxgleam::analysis::analyze(excerpt.samples,excerpt.rate);
    CHECK(analyzed.activeSec>7.5 && analyzed.voicedSec>7 && !analyzed.roomKnown &&
          std::abs(analyzed.samplePeak-0.05859375)<1e-9 && !fs::exists(rawPath));
    CHECK(source->decode({longRate,1}).samples[0]==excerpt.samples[0] &&
          fs::last_write_time(movedPath)==stamp);
    CHECK(fs::file_size(movedPath)==source->revision().packedBytes);
    std::cout<<"PASS: 2 exact decodes, 8 s selected Analysis, 3 stale fences, and same-byte inode swap rejected\n";
}
