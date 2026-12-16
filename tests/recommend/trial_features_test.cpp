#include "core/use_case/trial_features.hpp"
#include <chrono>
#include <iostream>
#include <random>

namespace {
namespace app=voxgleam::app;
namespace tr=app::trial;
namespace fs=std::filesystem;
constexpr auto yes=tr::Consent::confirmedLocally;
constexpr auto no=tr::Consent::none;
void check(bool ok,const char* why) {
    if (!ok) throw std::runtime_error(why);
}
class FixtureDir {
public:
    FixtureDir(int argc,char** argv) : keep(argc==2) {
        check(argc<=2,"usage: vg_trial_features [fresh retained synthetic-test directory]");
        if (keep) {
            path=fs::absolute(argv[1]);
            check(fs::create_directory(path),"new retained-test directory required");
            return;
        }
        std::random_device gen;
        for (int i=0;i<8;++i) {
            path=fs::temp_directory_path()/("vg-trial-"+std::to_string(gen())+"-"+std::to_string(gen()));
            if (fs::create_directory(path)) return;
        }
        throw std::runtime_error("no temp test directory");
    }
    ~FixtureDir() {
        if (!keep) { std::error_code error; fs::remove_all(path,error); }
    }
    fs::path path;
    bool keep;
};
std::string bytes(const fs::path& p) {
    std::ifstream f(p,std::ios::binary);
    check(bool(f),"fixture unreadable");
    return {std::istreambuf_iterator<char>(f),{}};
}
tr::Selection bind(const fs::path& p,app::SampleRange range,std::optional<unsigned> channel={}) {
    const app::detail::WavSource source(p);
    return {p,source.info.revision,range,channel,4};
}
std::vector<float> tone(unsigned rate,unsigned hz,int seconds=5) {
    std::vector<float> a(static_cast<std::size_t>(rate)*static_cast<std::size_t>(seconds));
    for (std::size_t i=0;i<a.size();++i)
        a[i]=static_cast<float>(.3*std::sin(2*std::numbers::pi*hz*i/rate));
    return a;
}
void stereo(const fs::path& file,unsigned rate,unsigned left,unsigned right) {
    const auto a=tone(rate,left), b=tone(rate,right);
    std::ofstream out(file,std::ios::binary);
    out.exceptions(std::ios::badbit|std::ios::failbit);
    const auto integer=[&](std::uint32_t n,int width) { app::detail::integer(out,n,width); };
    const std::uint32_t size=static_cast<std::uint32_t>(4*a.size());
    out.write("RIFF",4); integer(36+size,4); out.write("WAVEfmt ",8);
    integer(16,4); integer(1,2); integer(2,2);
    integer(rate,4); integer(rate*4,4); integer(4,2); integer(16,2);
    out.write("data",4); integer(size,4);
    for (std::size_t i=0;i<a.size();++i) {
        integer(static_cast<std::uint16_t>(std::lround(a[i]*32767)),2);
        integer(static_cast<std::uint16_t>(std::lround(b[i]*32767)),2);
    }
}
void bands(const fs::path& parent) {
    constexpr std::array<unsigned,7> hz{47,150,360,1050,3000,6000,12000};
    const auto p=parent/"bands.wav";
    for (unsigned rate:{44100u,48000u}) {
        for (std::size_t i=0;i<hz.size();++i) {
            app::detail::write_wav(p,rate,tone(rate,hz[i]));
            const auto s=bind(p,{0,rate*5});
            const auto result=tr::Trial::extract(s);
            if (!result.preview) throw std::runtime_error("band fixture failed at "+std::to_string(hz[i])+
                " Hz, reason "+std::to_string(static_cast<int>(result.error)));
            const auto& stats=result.preview->numbers();
            check(stats.sampleRateHz==rate && stats.activePct==100 &&
                  stats.samplePeakDbfs==-10 && stats.rmsDbfs==-13,"unweighted metrics and active gate");
            check(stats.relativeBandDb[i]==0,"dominant expected band not found");
            for (std::size_t j=0;j<hz.size();++j) {
                if (i!=j) check(stats.relativeBandDb[j]<=-15 && stats.relativeBandDb[j]>=-60,"separation or floor");
            }
            check(stats.integratedLufs.has_value()==stats.truePeakDbtp.has_value(),"partial metering");
        }
    }
}
void exactAndPrivate(const fs::path& parent) {
    constexpr unsigned rate=48000;
    const auto p=parent/"owner-DO_NOT_SHARE-voice.wav", twin=parent/"private-account-alias.wav";
    const auto signal=tone(rate,1050);
    const auto nan=(std::numeric_limits<float>::quiet_NaN)();
    std::vector<float> data(rate,nan); // unreadable before selection ...
    data.insert(data.end(),signal.begin(),signal.end());
    data.resize(rate*7,nan); // ... and after the exact first 5s.
    app::detail::write_wav(p,rate,data);
    fs::copy_file(p,twin);
    const auto before=bytes(p);
    auto s=bind(p,{rate,rate*6}), t=bind(twin,{rate,rate*6});
    const auto r=tr::Trial::extract(s), other=tr::Trial::extract(t);
    check(r.preview && other.preview && r.error==tr::Reason::none,"trimmed exact-five-second features");
    check(r.preview->numbers()==other.preview->numbers(),"path changed numeric result");
    check(!tr::Trial::forCopy(r.preview,s,tr::Aim::clarity,no),"no permission leaked text");
    check(!tr::Trial::forCopy({},s,tr::Aim::clarity,yes),"no preview leaked text");
    check(!tr::Trial::forCopy(r.preview,t,tr::Aim::clarity,yes),"different source at copy");
    auto changed=s; ++changed.ownerEpoch;
    check(!tr::Trial::forCopy(r.preview,changed,tr::Aim::clarity,yes),"away/back stale review");
    changed=s; ++changed.selected.startFrame;
    check(!tr::Trial::forCopy(r.preview,changed,tr::Aim::clarity,yes),"different range at copy");
    changed=s; changed.channel=0;
    check(!tr::Trial::forCopy(r.preview,changed,tr::Aim::clarity,yes),"different channel at copy");
    check(!tr::Trial::forCopy(r.preview,s,static_cast<tr::Aim>(90),yes),"unknown style");
    const auto prompt=tr::Trial::forCopy(r.preview,s,tr::Aim::clarity,yes);
    check(prompt && prompt==tr::Trial::forCopy(other.preview,t,tr::Aim::clarity,yes),"content-identical source serialized identifiers");
    check(prompt->size()<2048 && prompt->find("DO_NOT_SHARE")==std::string::npos &&
          prompt->find(twin.filename().string())==std::string::npos &&
          prompt->find(p.parent_path().string())==std::string::npos,"file metadata in prompt");
    check(bytes(p)==before && app::detail::metadata(p).lastWrite==s.revision.lastWrite,"source modified by analysis or copy");
    std::ofstream exportFixture(parent/"prompt.json",std::ios::binary);
    exportFixture<<*prompt<<'\n'; // Test fixture only; core never writes an output file.
    exportFixture.close();

    {
        // Same path and byte count, actual sample changed, metadata changed.
        std::fstream mutation(p,std::ios::binary|std::ios::in|std::ios::out);
        mutation.exceptions(std::ios::badbit|std::ios::failbit);
        const auto i=56+static_cast<std::size_t>(rate+133)*4;
        mutation.seekp(static_cast<std::streamoff>(i));
        mutation.put(static_cast<char>(static_cast<unsigned char>(before[i])^1u));
    }
    fs::last_write_time(p,s.revision.lastWrite+std::chrono::minutes(1));
    check(bytes(p)!=before && fs::file_size(p)==s.revision.fileBytes,"changed source fixture");
    check(!tr::Trial::forCopy(r.preview,s,tr::Aim::clarity,yes),"stale source copied");
    check(tr::Trial::extract(s).error==tr::Reason::binding,"stale source extracted");
}
void reject(const fs::path& parent) {
    constexpr unsigned rate=44100;
    const auto p=parent/"bad.wav";
    const auto expect=[&](const tr::Selection& s,tr::Reason reason) {
        const auto result=tr::Trial::extract(s);
        check(!result.preview && result.error==reason,"unexpected failure or manufactured stats");
    };
    app::detail::write_wav(p,rate,tone(rate,3000));
    expect(bind(p,{0,rate*5-1}),tr::Reason::shortSelection);
    expect(bind(p,{1,rate*5}),tr::Reason::binding);
    auto request=bind(p,{0,rate*5}); request.ownerEpoch=0;
    expect(request,tr::Reason::binding);
    std::stop_source stop; stop.request_stop();
    auto stopped=tr::Trial::extract(bind(p,{0,rate*5}),stop.get_token());
    check(stopped.error==tr::Reason::cancelled && !stopped.preview,"cancelled preview");
    const std::vector<float> silence(rate*5,0.f), clipped(rate*5,1.f), dc(rate*5,.3f);
    app::detail::write_wav(p,rate,silence);
    expect(bind(p,{0,rate*5}),tr::Reason::silence);
    auto click=silence; click[145]=.9f;
    app::detail::write_wav(p,rate,click);
    expect(bind(p,{0,rate*5}),tr::Reason::silence);
    app::detail::write_wav(p,rate,clipped);
    expect(bind(p,{0,rate*5}),tr::Reason::clipping);
    app::detail::write_wav(p,rate,dc);
    expect(bind(p,{0,rate*5}),tr::Reason::unusableSpectrum);
    app::detail::write_wav(p,rate,tone(rate,20000));
    expect(bind(p,{0,rate*5}),tr::Reason::unusableSpectrum);

    const auto stereoPath=parent/"stereo.wav";
    stereo(stereoPath,rate,150,12500);
    const auto b=bind(stereoPath,{0,rate*5});
    expect(b,tr::Reason::binding);
    auto invalid=b; invalid.channel=2;
    expect(invalid,tr::Reason::binding);
    for(unsigned lane:{0u,1u}) {
        auto explicitChannel=b; explicitChannel.channel=lane;
        const auto selected=tr::Trial::extract(explicitChannel);
        check(selected.preview && selected.preview->numbers().relativeBandDb[lane?6:1]==0,
              "stereo: selected channel not honored");
        check(selected.preview->numbers().relativeBandDb[lane?1:6]<=-60,
              "stereo was downmixed or wrong channel leaked");
    }
}
}

int main(int argc,char** argv) try {
    FixtureDir fresh(argc,argv);
    bands(fresh.path);
    exactAndPrivate(fresh.path);
    reject(fresh.path);
    std::cout<<"PASS trial metrics: 7 bands at 44.1/48 kHz, exact 5s, stereo, privacy, silence/stale/short/cancel\n";
    return 0;
} catch(const std::exception& e) {
    std::cerr<<"FAIL: "<<e.what()<<'\n';
    return 1;
}
