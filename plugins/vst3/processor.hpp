#pragma once
#include "preset.hpp"
#include <mutex>

class VoxGleam final : public juce::AudioProcessor, private juce::AudioProcessorParameter::Listener {
    static constexpr auto eqId = "smoke.eq.enabled";
    juce::AudioParameterBool* eq{};
    std::array<voxgleam::dsp::Chain, 2> chain;
    vg::Snapshot target;
    vg::Params last{};
    bool ready = false;
    std::atomic<std::uint32_t> lastStopped{0};
    std::atomic<std::uint64_t> revision{0};
    mutable std::mutex control; // GUI / host state only; never acquired in processBlock.
    vg::Preset active;
    std::optional<vg::Preset> previous;
    std::uint64_t undoAt{};
    juce::MemoryBlock incompatible;
    bool locked = false;

    void parameterValueChanged(int, float) override { ++revision; }
    void parameterGestureChanged(int, bool) override { ++revision; }
    bool stopped() const noexcept {
        const auto t = lastStopped.load();
        return t != 0 && juce::Time::getMillisecondCounter() - t <= 1000u;
    }
    void checkTransport() noexcept {
        std::uint32_t safeTime{};
        if (ready)
            if (auto* head = getPlayHead())
                if (auto info = head->getPosition())
                    if (!info->getIsPlaying() && !info->getIsRecording())
                        safeTime = juce::Time::getMillisecondCounter();
        lastStopped.store(safeTime);
    }
    vg::Params desired() noexcept {
        vg::Params p;
        if (eq->get()) p.eq[0] = {2800, 1, 3}; // test signal replaces, never stacks
        else if (!target.read(p)) p = last;
        return p;
    }

public:
    VoxGleam() : AudioProcessor(BusesProperties().withInput("Input", juce::AudioChannelSet::stereo(), true)
                                                .withOutput("Output", juce::AudioChannelSet::stereo(), true)) {
        eq = new juce::AudioParameterBool(juce::ParameterID{eqId,1}, "Test EQ (+3 dB at 2.8 kHz)", false);
        addParameter(eq);
        eq->addListener(this);
    }
    ~VoxGleam() override { eq->removeListener(this); }
    const juce::String getName() const override { return "VoxGleam"; }
    bool isBusesLayoutSupported(const BusesLayout& b) const override {
        auto out = b.getMainOutputChannelSet();
        return b.getMainInputChannelSet() == out &&
            (out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo());
    }
    void prepareToPlay(double rate, int) override {
        lastStopped = 0;
        last = desired();
        ready = chain[0].prepare(rate, last) && chain[1].prepare(rate, last);
    }
    void reset() override { for (auto& c : chain) c.reset(); }
    void releaseResources() override { lastStopped = 0; ready = false; }
    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override {
        juce::ScopedNoDenormals noDenormals;
        checkTransport();
        if (!ready) return;
        const auto next = desired();
        if (last != next && chain[0].setParams(next) && chain[1].setParams(next)) last = next;
        for (int ch = 0; ch < std::min(buffer.getNumChannels(), 2); ++ch)
            chain[ch].process(buffer.getWritePointer(ch), static_cast<std::size_t>(buffer.getNumSamples()));
    }
    void processBlockBypassed(juce::AudioBuffer<float>& b, juce::MidiBuffer& m) override {
        lastStopped = 0;
        AudioProcessor::processBlockBypassed(b, m);
    }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0; }
    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override;
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int,const juce::String&) override {}

    struct View {
        juce::String active;
        std::uint64_t version;
        bool canUndo, stopped, testEQ, locked;
    };
    View view() const {
        const std::lock_guard guard(control);
        const auto v = revision.load();
        return {active.id, v, previous.has_value() && undoAt == v, stopped(), eq->get(), locked};
    }
    juce::AudioParameterBool& testSwitch() { return *eq; }
    // An empty argument requests undo, a dry preset explicitly returns to unity.
    // Never called by load, compare, preview, automation or audio processing.
    bool commit(const std::optional<vg::Preset>& selected, std::uint64_t expected, bool confirmed) {
        {
            const std::lock_guard guard(control);
            if (!confirmed || !stopped() || eq->get() || locked || revision.load() != expected) return false;
            if (selected) {
                if (!voxgleam::dsp::valid(selected->p) || selected->json == active.json) return false;
            } else if (!previous || undoAt != expected) return false;
            if (!revision.compare_exchange_strong(expected, expected + 1)) return false;
            if (selected) {
                previous = active;
                active = *selected;
                undoAt = expected + 1;
            } else {
                active = *previous;
                previous.reset();
            }
            target.publish(active.p);
        }
        updateHostDisplay(ChangeDetails{}.withNonParameterStateChanged(true));
        return true;
    }
    void getStateInformation(juce::MemoryBlock& dest) override {
        const std::lock_guard guard(control);
        if (locked) { dest = incompatible; return; }
        juce::XmlElement state("VoxGleamStateV2");
        state.setAttribute("eq", eq->get() ? 1 : 0);
        state.setAttribute("preset", active.json);
        if (previous && undoAt == revision.load()) state.setAttribute("undo", previous->json);
        copyXmlToBinary(state, dest);
    }
    void setStateInformation(const void* data, int size) override {
        if (!data || size <= 0) return;
        const std::lock_guard guard(control);
        constexpr int maxBytes = 65536;
        auto xml = size <= maxBytes ? getXmlFromBinary(data, size) : nullptr;
        auto refuse = [&] {
            // Retain opaque, unsupported host blobs (within our state size bound).
            locked = true;
            incompatible.setSize(0);
            if (size <= maxBytes) incompatible.append(data, static_cast<std::size_t>(size));
            ++revision;
        };
        vg::Preset restored;
        std::optional<vg::Preset> undo;
        bool test = false;
        if (xml && xml->hasTagName("VoxGleamStateV1")) {
            auto* node = xml->getChildByAttribute("id", eqId);
            if (!node || !node->hasAttribute("value")) return refuse();
            test = node->getDoubleAttribute("value") >= .5;
        } else if (xml && xml->hasTagName("VoxGleamStateV2")) {
            const auto flag = xml->getStringAttribute("eq");
            if ((flag != "0" && flag != "1") || !xml->hasAttribute("preset")) return refuse();
            test = flag == "1";
            auto parse = [&](const char* key) -> std::optional<vg::Preset> {
                auto raw = xml->getStringAttribute(key);
                if (raw.isEmpty()) return vg::Preset{};
                return vg::Preset::parse(raw);
            };
            auto p = parse("preset");
            if (!p) return refuse();
            restored = *p;
            if (xml->hasAttribute("undo")) {
                undo = parse("undo");
                if (!undo) return refuse();
            }
        } else return refuse();
        incompatible.setSize(0);
        locked = false;
        active = restored;
        previous = undo;
        target.publish(active.p);
        *eq = test;
        undoAt = ++revision;
    }
};
