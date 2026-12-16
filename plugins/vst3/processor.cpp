#include "processor.hpp"

class VoxGleamEditor final : public juce::AudioProcessorEditor, private juce::Timer {
    VoxGleam& processor;
    juce::Label title, current, next, status;
    juce::TextButton open{"Import preset JSON"}, dry{"Select dry"}, apply{"Apply"}, undo{"Undo"};
    juce::ToggleButton safe{"Isolated project, monitoring muted, automation write OFF"};
    juce::ToggleButton smoke{"Test only: +3 dB at 2.8 kHz (overrides preset)"};
    juce::ButtonParameterAttachment test;
    std::optional<vg::Preset> pending;
    std::uint64_t stagedAt{};
    std::unique_ptr<juce::FileChooser> chooser;

    void stage(std::optional<vg::Preset> value, std::uint64_t version) {
        pending = value;
        stagedAt = version;
        safe.setToggleState(false, juce::dontSendNotification);
        next.setText(value ? "Selected: " + value->id + "   /   Trim " + juce::String(value->p.outputDb, 2) + " dB   (not applied)"
                           : "No valid selection. Use a standalone preset-*.json.", juce::dontSendNotification);
        timerCallback();
    }
    void submit(bool revert) {
        const auto version = revert ? processor.view().version : stagedAt;
        const bool ok = (revert || pending) &&
            processor.commit(revert ? std::nullopt : pending, version, safe.getToggleState());
        pending.reset();
        safe.setToggleState(false, juce::dontSendNotification);
        next.setText(ok ? "Changed. Check levels before turning monitoring on."
                        : "No change. Select a different preset, then confirm again.", juce::dontSendNotification);
        timerCallback();
    }
    void timerCallback() override {
        const auto s = processor.view();
        if (pending && stagedAt != s.version) {
            pending.reset();
            next.setText("Host state changed. Select again.", juce::dontSendNotification);
            safe.setToggleState(false, juce::dontSendNotification);
        }
        const bool allowed = !s.locked && s.stopped && !s.testEQ;
        if (!allowed) safe.setToggleState(false, juce::dontSendNotification);
        safe.setEnabled(allowed);
        smoke.setEnabled(!s.locked);
        apply.setEnabled(allowed && safe.getToggleState() && pending.has_value());
        undo.setEnabled(allowed && safe.getToggleState() && s.canUndo);
        current.setText("Active: " + s.active + (s.testEQ ? "   /   Test EQ override" : ""), juce::dontSendNotification);
        status.setText(s.locked ? "Unknown state. Do not overwrite the project."
              : s.testEQ ? "Turn Test EQ off to apply or undo."
              : !s.stopped ? "Locked: waiting for a stopped, non-recording host."
              : "Stopped. Import only stages settings. No preview audio.", juce::dontSendNotification);
    }
public:
    explicit VoxGleamEditor(VoxGleam& p) : AudioProcessorEditor(p), processor(p), test(p.testSwitch(), smoke) {
        for (auto* l : {&title, &current, &next, &status}) addAndMakeVisible(*l);
        for (auto* b : {&open, &dry, &apply, &undo}) addAndMakeVisible(*b);
        addAndMakeVisible(safe); addAndMakeVisible(smoke);
        title.setFont(juce::FontOptions(24, juce::Font::bold));
        title.setText("VoxGleam    /    Studio test", juce::dontSendNotification);
        current.setColour(juce::Label::textColourId, juce::Colour(0xff86ddc9));
        apply.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff087968));
        next.setText("Choose a preset from your offline listening session.", juce::dontSendNotification);
        open.onClick = [this] {
            const auto version = processor.view().version;
            chooser = std::make_unique<juce::FileChooser>("Choose preset-*.json", juce::File{}, "*.json");
            chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                [self = juce::Component::SafePointer<VoxGleamEditor>(this), version](const juce::FileChooser& f) {
                    if (self && f.getResult() != juce::File{}) self->stage(vg::Preset::fromFile(f.getResult()), version);
                });
        };
        dry.onClick = [this] { stage(vg::Preset{}, processor.view().version); };
        apply.onClick = [this] { submit(false); };
        undo.onClick = [this] { submit(true); };
        safe.onClick = [this] { timerCallback(); };
        setSize(500, 345);
        timerCallback();
        startTimerHz(8);
    }
    void resized() override {
        title.setBounds(18,12,465,34); current.setBounds(18,46,465,24);
        open.setBounds(22,83,212,34); dry.setBounds(244,83,120,34);
        next.setBounds(18,123,465,26); status.setBounds(18,159,465,26);
        safe.setBounds(18,192,470,30);
        apply.setBounds(22,234,212,36); undo.setBounds(244,234,120,36);
        smoke.setBounds(18,294,465,32);
    }
    void paint(juce::Graphics& g) override { g.fillAll(juce::Colour(0xff151e29)); }
};
juce::AudioProcessorEditor* VoxGleam::createEditor() { return new VoxGleamEditor(*this); }
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new VoxGleam(); }
