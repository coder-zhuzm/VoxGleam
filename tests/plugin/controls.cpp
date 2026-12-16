#include "processor.hpp"
#include <iostream>
#include <stdexcept>
#define CHECK(c) do { if (!(c)) throw std::runtime_error(#c); } while(false)

struct Host : juce::AudioPlayHead {
    PositionInfo pos;
    juce::Optional<PositionInfo> getPosition() const override { return pos; }
};
int main(int argc, char** argv) {
    try {
        juce::ScopedJuceInitialiser_GUI init;
        CHECK(argc == 2);
        auto preset = vg::Preset::fromFile(juce::File::getCurrentWorkingDirectory().getChildFile(argv[1]));
        CHECK(preset);
        CHECK(!vg::Preset::parse(preset->json.replace("schemaVersion\":1", "schemaVersion\":7")));
        CHECK(!vg::Preset::parse(preset->json.replace("2800", "88000")));
        CHECK(!vg::Preset::parse(preset->json + " junk"));
        Host host;
        VoxGleam p, second;
        p.prepareToPlay(48000,128);
        juce::AudioBuffer<float> b(2,128);
        juce::MidiBuffer m;
        const auto tick = [&] {
            b.clear();
            for (int i=0; i<128; ++i) b.setSample(0,i,.02f);
            p.processBlock(b,m);
            CHECK(b.getSample(1,127) == 0);
            return b.getSample(0,127);
        };
        auto apply = [&] { return p.commit(preset,p.view().version,true); };
        auto undo = [&] { return p.commit({},p.view().version,true); };
        CHECK(tick()==.02f && !apply());
        p.setPlayHead(&host);
        host.pos.setIsPlaying(true); tick(); CHECK(!apply());
        host.pos.setIsPlaying(false); host.pos.setIsRecording(true); tick(); CHECK(!apply());
        host.pos.setIsRecording(false); tick();
        CHECK(!p.commit(preset,p.view().version,false));
        CHECK(apply() && p.view().active=="clear" && second.view().active=="dry");
        for (int i=0;i<50;++i) tick();
        CHECK(std::abs(tick()-.02f)>.0001f);
        juce::MemoryBlock state;
        p.getStateInformation(state);
        second.setStateInformation(state.getData(),static_cast<int>(state.getSize()));
        CHECK(second.view().active=="clear" && second.view().canUndo && !second.view().locked);
        tick(); CHECK(undo()); CHECK(!undo());
        for (int i=0;i<50;++i) tick();
        CHECK(tick()==.02f && second.view().active=="clear");
        const auto stale = p.view().version;
        p.testSwitch()=true; tick(); CHECK(!apply());
        p.testSwitch()=false; tick(); CHECK(!p.commit(preset,stale,true));
        for (int i=0;i<100;++i) { tick(); CHECK(apply()); tick(); CHECK(undo()); }
        juce::MemoryBlock bad("future",6), saved;
        second.setStateInformation(bad.getData(),6);
        second.getStateInformation(saved);
        CHECK(second.view().locked && bad==saved);
        std::cout << "PASS: schema, stopped/playing/recording, explicit confirmation, DSP, isolation, "
                     "restore, undo, automation conflict, 100 cycles, unknown state preservation\n";
        return 0;
    } catch (const std::exception& e) { std::cerr<<"FAIL: "<<e.what()<<'\n'; return 1; }
}
