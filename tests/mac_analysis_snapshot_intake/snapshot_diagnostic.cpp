#include "core/use_case/snapshot_diagnostic.hpp"
#include <cstdlib>
#include <iostream>
#include <string_view>

using namespace voxgleam::app;
namespace d=voxgleam::app::detail;

void check(bool value,unsigned line) {
    if(!value) { std::cerr<<"failed at line "<<line<<'\n'; std::exit(EXIT_FAILURE); }
}
#define CHECK(...) check(static_cast<bool>((__VA_ARGS__)),__LINE__)
void invalid(auto&& fn,std::string_view message) {
    try { fn(); }
    catch(const d::Invalid& e) { CHECK(std::string_view{e.what()}==message); return; }
    CHECK(false);
}

Pcm24Snapshot::Owner fixture(unsigned rate,unsigned seconds) {
    std::vector<unsigned char> bytes(44+std::size_t(rate)*seconds*3);
    const auto put=[&](unsigned offset,std::uint32_t number,unsigned count) {
        for(unsigned i=0;i<count;++i) bytes[offset+i]=static_cast<unsigned char>(number>>(8*i));
    };
    const auto tag=[&](unsigned off,std::string_view s) {
        std::copy(s.begin(),s.end(),bytes.begin()+off);
    };
    tag(0,"RIFF"); put(4,static_cast<std::uint32_t>(bytes.size()-8),4);
    tag(8,"WAVEfmt "); put(16,16,4); put(20,1,2); put(22,1,2);
    put(24,rate,4); put(28,rate*3,4); put(32,3,2); put(34,24,2);
    tag(36,"data"); put(40,rate*seconds*3,4);
    // A selected nonzero sample after a silent guard; a stronger sample outside selection.
    bytes[44+2]=0x60;
    bytes[44+3*rate+2]=0x20;
    Pcm24Snapshot::Builder builder(bytes.size());
    builder.append(bytes);
    return std::move(builder).seal();
}

int main() {
    auto source=fixture(48000,31);
    const auto revision=source->revision();
    const SampleRange inner{48000,8*48000};
    const auto result=diagnoseSnapshot(source,revision,inner);
    CHECK(result.selection==inner && result.revision==revision);
    CHECK(result.diagnostics.samplePeak==0.25 && !result.diagnostics.roomKnown);
    CHECK(source->decode({0,1}).samples[0]==.75f);
    auto wrong=revision;
    wrong.sha256[0]=wrong.sha256[0]=='0'?'1':'0';
    invalid([&]{ (void)diagnoseSnapshot(source,wrong,inner); },"PCM24 diagnostic source revision mismatch");
    invalid([&]{ (void)diagnoseSnapshot({},revision,inner); },"PCM24 diagnostic source revision mismatch");
    for(const auto bad:{SampleRange{0,0},SampleRange{revision.totalFrames,1},
                        SampleRange{10,UINT64_MAX}})
        invalid([&]{ (void)diagnoseSnapshot(source,revision,bad); },"diagnostic selection outside PCM24 snapshot");
    invalid([&]{ (void)diagnoseSnapshot(source,revision,{48000,30*48000+1});
        },"diagnostic selection outside PCM24 snapshot");
    invalid([&]{ (void)diagnoseSnapshot(source,revision,{0,30*48000+1});
        },"select no more than 30 seconds for a snapshot diagnostic");
    const auto atLimit=diagnoseSnapshot(source,revision,{48000,30*48000});
    CHECK(atLimit.selection.frameCount==1440000 && atLimit.diagnostics.samplePeak==.25);
    const auto source44=fixture(44100,31);
    invalid([&]{ (void)diagnoseSnapshot(source44,source44->revision(),{0,30*44100+1});
        },"select no more than 30 seconds for a snapshot diagnostic");
    std::stop_source stop;
    stop.request_stop();
    try { (void)diagnoseSnapshot(source,revision,inner,stop.get_token()); CHECK(false); }
    catch (const d::Cancelled&) {}
    CHECK(diagnoseSnapshot(source,revision,inner).diagnostics.samplePeak==.25);
    std::cout<<"PASS: transient diagnostic provenance, exact selection, 30 s ceiling, bad revision and cancellation\n";
}
