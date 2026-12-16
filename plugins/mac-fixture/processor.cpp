#include <juce_audio_processors/juce_audio_processors.h>

namespace {
class MacMetadataFixture final : public juce::AudioProcessor {
public:
    MacMetadataFixture()
        : AudioProcessor(BusesProperties().withInput("Input",juce::AudioChannelSet::stereo(),true)
                                         .withOutput("Output",juce::AudioChannelSet::stereo(),true)) {}
    const juce::String getName() const override { return "VoxGleam Mac Fixture"; }
    void prepareToPlay(double,int) override {}
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout& layout) const override {
        const auto out=layout.getMainOutputChannelSet();
        return out==layout.getMainInputChannelSet() &&
            (out==juce::AudioChannelSet::mono() || out==juce::AudioChannelSet::stereo());
    }
    // Pass-through metadata fixture; never owns a device, host or GUI.
    void processBlock(juce::AudioBuffer<float>&,juce::MidiBuffer&) override {}
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }
    bool hasEditor() const override { return false; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int,const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock& out) override { out.reset(); }
    void setStateInformation(const void*,int) override {}
};
}
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new MacMetadataFixture; }
