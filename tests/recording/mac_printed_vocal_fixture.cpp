#include "core/recording/mac_printed_vocal.hpp"
#include "core/recording/mac_raw_input.hpp"
#include "core/recording/native_printed_vocal_destination.hpp"

#include <cstdlib>
#include <fstream>
#include <iostream>

namespace f=std::filesystem;
namespace pg=voxgleam::recording::native_printed_vocal_destination;
namespace mac=voxgleam::recording::mac_raw;
namespace printed=voxgleam::recording::mac_printed_vocal;
namespace raw=voxgleam::recording::raw_input;
using voxgleam::recording::TakeStatus;
using voxgleam::rack::scene::Scene;

namespace {
void require(bool pass,const char* name) {
    if (!pass) { std::cerr<<"FAIL "<<name<<'\n'; std::exit(1); }
}
struct Root {
    Root() {
        auto pattern=(f::canonical(f::temp_directory_path())/"voxgleam-printed-fixture-XXXXXX").string();
        const auto chosen=::mkdtemp(pattern.data());
        require(chosen,"create private fixture root");
        path=chosen;
        dir.reset(::open(path.c_str(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC));
        require(bool(dir),"retain reviewed root");
    }
    ~Root() { std::error_code ec; f::remove_all(path,ec); }
    f::path path;
    pg::fd::Fd dir;
};
constexpr unsigned count=64, blocks=95;
struct Take {
    Take(unsigned rate)
        :selected{11,7,4,rate,2,1},fresh{selected,true,true,true},
         lease(next.reserve(selected,fresh,true)) {
        require(lease && next.prepared(lease,fresh),"same exact selection post-open");
        other.fill(.67f); // distinguish physically selected channel, never record this lane
    }
    void start(const f::path& final,const Scene& scene,std::shared_ptr<pg::Writer> writer) {
        const auto settings=printed::Settings::fromScene(scene);
        dsp=std::make_unique<printed::Processor>();
        require(settings && dsp->prepare(selected.rate,*settings),"real built-in DSP configuration");
        const auto bind=dsp->binding();
        require(bind.latencyFrames==0u && bind.sampleRate==selected.rate,"exact-rate direct path");
        require(writer && next.startPrinted(lease,final,fresh,bind,std::move(writer)),"typed paired writer");
    }
    raw::Feed push(double timestamp,unsigned n=count) {
        return mac::deliver(next,lease,selected,
            std::array{mac::Lane{other.data(),unsigned(n*sizeof(float)),1},
                       mac::Lane{samples.data(),unsigned(n*sizeof(float)),1}},
            n,timestamp,true);
    }
    raw::Choice selected;
    raw::Observation fresh;
    std::unique_ptr<printed::Processor> dsp;
    raw::Take next;
    raw::Id lease;
    std::array<float,count> other{},samples{};
};

std::vector<unsigned char> blob(const f::path& path) {
    std::ifstream in(path,std::ios::binary);
    require(bool(in),"read WAV");
    return {std::istreambuf_iterator<char>(in),{}};
}
int pcm(const std::vector<unsigned char>& wav,unsigned ch,unsigned frame,unsigned channel=0) {
    const auto i=44u+3u*(ch*frame+channel);
    require(i+2<wav.size(),"PCM bound");
    const auto bits=unsigned(wav[i]) | (unsigned(wav[i+1])<<8) | (unsigned(wav[i+2])<<16);
    return int(bits)-((bits&0x800000u)?0x1000000:0);
}

void verifyPair(unsigned rate,bool withSends) {
    Root root;
    const auto final=root.path/"take";
    Take take(rate);
    Scene scene;
    scene.mic.gain=.5f;
    if (withSends) {
        scene.sendSettings.delayMs=20;
        scene.sends={true,.50f,.50f};
    }
    // These buses must not touch the printed vocal. A live-output graph
    // configured like this would be muted/soloed or have zero master gain.
    scene.backing={2.f,false,true};
    scene.mainMute=true;
    scene.mainGain=0;
    take.start(final,scene,pg::Writer::begin({root.dir.get(),true},final,rate));
    printed::DrainWorker worker;
    require(worker.start(take.next,take.lease),"independent live consumer");
    require(!worker.start(take.next,take.lease),"no second consumer");
    constexpr double at=1024;
    constexpr unsigned offset=63;
    std::atomic_bool produced{true};
    std::jthread callback([&] {
        for (unsigned i=0;i<blocks;++i) {
            take.samples.fill(0.f);
            if (!i) take.samples[offset]=.5f;
            if (!withSends && i+1==blocks) take.samples.back()=-.25f;
            if (take.push(at+double(i*count))!=raw::Feed::queued) {
                produced.store(false);
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    });
    // No owner-thread service() during a simulated GUI stall that lasts
    // longer than 32 × the paced callbacks. Only the production drain worker
    // consumes while the exact descriptor producer spans many ring wraps.
    std::this_thread::sleep_for(std::chrono::milliseconds(110));
    callback.join();
    require(produced.load(),"record across GUI stall (more than 32 blocks)");
    require(!f::exists(final),"no user-visible half-pair");
    require(take.next.stop(take.lease),"user Stop");
    require(take.push(at+double(blocks*count))==raw::Feed::stopBoundary,"exact stop boundary");
    require(!take.next.close(take.lease,raw::Drain::unknown),"uncertain close must not publish");
    require(worker.join(),"writer ownership returned");
    const auto done=take.next.close(take.lease,raw::Drain::closedAndDrained);
    require(done && done->completion==raw::Phase::sealed && done->kind==raw::RecordingKind::rawAndPrintedVocal &&
            done->writer.status==TakeStatus::published && done->writer.frames==blocks*count &&
            done->firstFrame==at && done->endFrame==at+blocks*count,"exact same-clock pair receipt");
    const auto dry=blob(final/"raw.wav"),wet=blob(final/"wet.wav");
    constexpr unsigned frames=count*blocks;
    require(dry.size()==44u+3u*frames && wet.size()==44u+6u*frames,"PCM24 lengths agree; no tails");
    require(dry[22]==1 && wet[22]==2 && dry[34]==24 && wet[34]==24,"mono RAW and stereo Wet PCM24");
    for (unsigned frame=0;frame<frames;++frame) {
        require(pcm(dry,1,frame)==(frame==offset?4194304:(!withSends && frame+1==frames?-2097152:0)),
                "RAW is exactly selected physical input, unchanged");
        if (!withSends) {
            const int expected=frame==offset?2097152:(frame+1==frames?-1048576:0);
            require(pcm(wet,2,frame)==expected && pcm(wet,2,frame,1)==expected,
                    "nonidentical processed vocal remains sample-aligned");
        }
    }
    if (withSends) {
        const auto echo=offset+rate*20/1000;
        const auto room=offset+rate*23/1000;
        for (unsigned ch=0;ch<2;++ch) {
            require(pcm(wet,2,offset,ch)==2097152 && pcm(wet,2,offset-1,ch)==0,
                    "true Wet contains same-frame direct vocal, no processing delay");
            require(pcm(wet,2,echo,ch)==1048576 && pcm(wet,2,echo-1,ch)==0,
                    "actual delay return added to Wet only");
        }
        require(pcm(wet,2,room)>300000 && pcm(wet,2,room,1)==0,
                "stereo room return uses actual current settings");
    }
    require(!f::exists(final/"mix.wav") && !f::exists(final/"dry.wav"),"only requested two stems");
}

enum class Fault { clockGap, existingDestination, replacedWet };
void failsClosed(Fault issue) {
    Root root;
    const auto dst=root.path/"take";
    require(!pg::Writer::begin({root.dir.get(),false},dst,48000),"no implicit folder authority");
    Take take(48000);
    Scene scene;
    take.start(dst,scene,pg::Writer::begin({root.dir.get(),true},dst,48000));
    take.samples[0]=.20f;
    require(take.push(400)==raw::Feed::queued,"input before synthetic failure");
    if (issue==Fault::clockGap) {
        require(take.push(465)==raw::Feed::rejected,"stale/skipped input frame rejected");
    } else {
        take.next.service(take.lease); // no drain worker for short synchronous fault fixture
        if(issue==Fault::existingDestination) {
            f::create_directory(dst);
            std::ofstream(dst/"keep")<<"untouched";
        } else {
            const auto stage=f::directory_iterator(root.path)->path();
            f::remove(stage/"wet.wav");
            std::ofstream(stage/"wet.wav")<<"not our file";
        }
        require(take.next.stop(take.lease) && take.push(464)==raw::Feed::stopBoundary,
                "stop can only publish at exact callback boundary");
    }
    const auto done=take.next.close(take.lease,raw::Drain::closedAndDrained);
    require(done && done->writer.status!=TakeStatus::published &&
            !done->writer.frames && !f::exists(dst/"raw.wav") && !f::exists(dst/"wet.wav"),
            "no half pair or silent RAW fallback");
    if (issue==Fault::existingDestination) {
        require(done->writer.status==TakeStatus::destinationExists && f::exists(dst/"keep"),"no clobber of existing destination");
    } else {
        require(!f::exists(dst),"no result directory on fault");
        if (issue==Fault::replacedWet) {
            const auto stage=f::directory_iterator(root.path)->path();
            require(f::exists(stage/"wet.wav"),"cleanup never removes another inode");
        }
    }
}

void controls() {
    Scene scene;
    scene.slots[1]=voxgleam::rack::scene::Insert{};
    require(!printed::Settings::fromScene(scene),"active third-party insert rejected, never bypassed");
    scene.slots[1]->bypass=true;
    require(printed::Settings::fromScene(scene).has_value(),"explicit third-party bypass does not load code");
    for (auto rate:{44100u,48000u})
        require(!printed::acceptablePeriod(rate,63) && printed::acceptablePeriod(rate,64) &&
                printed::acceptablePeriod(rate,2048) && !printed::acceptablePeriod(rate,2049),
                "supported fixed callback periods are exact");
    require(!printed::acceptablePeriod(96000,512),"non-tested rate does not arm paired capture");
}
}
int main() {
    controls();
    for (unsigned rate:{44100,48000}) {
        verifyPair(rate,false);
        verifyPair(rate,true);
    }
    failsClosed(Fault::clockGap);
    failsClosed(Fault::existingDestination);
    failsClosed(Fault::replacedWet);
    std::cout<<"PASS paired Mac adapter: 44.1/48 kHz fixed-period RAW, built-in Wet and ADC callback contract\n";
}
