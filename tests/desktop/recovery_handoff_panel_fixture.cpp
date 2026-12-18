// Mounted handoff card with synthetic chooser/clipboard and temporary files.
// No Python, shell, recorder, browsing of user files, or machine clipboard.
#include "apps/desktop/recovery_handoff_panel.hpp"
#include <cstdio>
#include <stdexcept>
#include <vector>

namespace {
using Panel = desktop::RecoveryHandoffPanel;
void check(bool ok, const char* note) {
    if (!ok) throw std::runtime_error(note);
}

template<class T>
T& control(Panel& panel, const char* id) {
    auto* component = dynamic_cast<T*>(panel.findChildWithID(id));
    check(component != nullptr, id);
    return *component;
}

void click(Panel& panel, const char* id) {
    auto& button = control<juce::TextButton>(panel,id);
    check(button.isShowing() && button.isEnabled(), id);
    // Invoke the mounted control's handler synchronously; native click
    // delivery and integration are covered by the separate Workbench fixture.
    check(static_cast<bool>(button.onClick),"missing mounted click handler");
    button.onClick();
}

void verify() {
    const juce::TemporaryFile scratch("voxgleam-handoff");
    const auto root = scratch.getFile();
    const auto stage = root.getChildFile(".voxgleam-take-13-27");
    const auto stem = stage.getChildFile("raw.wav");
    const auto destination = root.getChildFile("take-13-27-recovered");
    check(stage.createDirectory().wasOk() && stem.replaceWithText("original audio sentinel"), "fixture setup");
    struct Cleanup {
        juce::File root;
        ~Cleanup() { root.deleteRecursively(); }
    } cleanup{root};

    std::vector<Panel::Choice> requests;
    std::vector<Panel::Chosen> callbacks;
    juce::StringArray clips;
    auto panel = std::make_unique<Panel>(Panel::Actions{
        [&](Panel::Choice kind, Panel::Chosen callback) {
            requests.push_back(kind);
            callbacks.push_back(std::move(callback));
        },
        [&](const juce::String& value) { clips.add(value); }
    });
    panel->setBounds(60,60,230,301);
    panel->addToDesktop(juce::ComponentPeer::windowHasTitleBar);
    panel->setVisible(true);
    panel->setHandoffActive(true);
    auto stagePath = [&] { return control<juce::TextEditor>(*panel,"recovery.stagePath").getText(); };
    auto outputPath = [&] { return control<juce::TextEditor>(*panel,"recovery.outputPath").getText(); };
    auto enabled = [&](const char* id) { return control<juce::TextButton>(*panel,id).isEnabled(); };
    auto respond = [&](std::size_t i, const juce::File& file) {
        check(callbacks.size() == i+1,"chooser was not called exactly once");
        callbacks[i](file);
    };
    auto editName = [&](const juce::String& name) {
        auto& editor = control<juce::TextEditor>(*panel,"recovery.outputName");
        editor.setText(name,false);
        check(static_cast<bool>(editor.onTextChange),"missing name editor handler");
        editor.onTextChange();
    };
    constexpr const char* stagePick = "recovery.pickStage";
    constexpr const char* parentPick = "recovery.pickOutputParent";
    constexpr const char* copySource = "recovery.copyStage";
    constexpr const char* copyTarget = "recovery.copyOutput";
    check(!enabled(parentPick) && !enabled(copySource) && !enabled(copyTarget), "empty state offers paths");
    auto& instructions = control<juce::TextEditor>(*panel,"analysis.takeRecovery.instructions");
    check(instructions.getHeight() >= 90 && instructions.isReadOnly() && instructions.getText().contains("EXPORT"),
          "minimum column clips or loses read-only instructions");
    click(*panel,"recovery.copyCommand");
#if JUCE_WINDOWS
    check(clips[0] == "py -3 -B scripts/recording/recover_take.py guided", "unexpected Windows command");
#else
    check(clips[0] == "python3 -B scripts/recording/recover_take.py guided", "unexpected POSIX command");
#endif

    click(*panel,stagePick);
    check(requests.back() == Panel::Choice::stoppedStage, "wrong source chooser");
    respond(0,root.getChildFile("raw.wav"));
    check(stagePath().isEmpty() && !enabled(copySource), "ordinary WAV accepted as a stage");
#if !JUCE_WINDOWS
    click(*panel,stagePick);
    respond(1,root.getChildFile("line\nEXPORT").getChildFile(".voxgleam-take-13-27"));
    check(stagePath().isEmpty() && !enabled(copySource), "multiline prompt accepted");
    std::size_t next = 2;
#else
    std::size_t next = 1;
#endif
    click(*panel,stagePick);
    respond(next++,stage);
    panel->setHandoffActive(true); // routine Workbench update, not a new session
    check(stagePath() == stage.getFullPathName() && enabled(parentPick), "explicit selection discarded");
    check(clips.size() == 1, "chooser copied without an explicit click");
    click(*panel,copySource);
    check(clips[1] == stage.getFullPathName(), "source path changed or was shell-quoted");

    click(*panel,parentPick);
    check(requests.back() == Panel::Choice::outputParent,"wrong target chooser");
    respond(next++,stage);
    check(outputPath().isEmpty() && !enabled(copyTarget), "stage as parent accepted");
    click(*panel,parentPick);
    respond(next++,stage.getChildFile("other"));
    check(outputPath().isEmpty() && !enabled(copyTarget), "nested path accepted");
    click(*panel,parentPick);
    respond(next++,root.getChildFile(".VOXGLEAM-TAKE-13-27").getChildFile("other"));
    check(outputPath().isEmpty() && !enabled(copyTarget), "case-folded nested path accepted");

    click(*panel,parentPick);
    respond(next++,root);
    check(outputPath() == destination.getFullPathName() && enabled(copyTarget), "safe sibling not proposed");
    editName("../take-13-27-recovered");
    check(outputPath().isEmpty() && !enabled(copyTarget), "path instead of leaf accepted");
    editName("raw.wav");
    check(outputPath().isEmpty() && !enabled(copyTarget), "source audio name accepted");
    editName("take-13-27-recovered");
    click(*panel,copyTarget);
    check(clips.size() == 3 && clips[2] == destination.getFullPathName(), "wrong output clipboard payload");
    check(!destination.exists(), "preparing paths modified the filesystem");

    click(*panel,parentPick);
    respond(next++,juce::File{});
    check(outputPath().isEmpty() && !enabled(copyTarget) && enabled(copySource), "cancel left a stale output");
    click(*panel,parentPick);
    check(callbacks.size() == next+1, "missing pending chooser");
    auto stale = callbacks[next++];
    panel->setHandoffActive(false);
    panel->setHandoffActive(true);
    click(*panel,stagePick);
    stale(root);
    check(stagePath().isEmpty() && outputPath().isEmpty(), "older callback took over new picker");
    respond(next++,stage);
    auto duplicate = callbacks[next-1];
    duplicate(root.getChildFile(".voxgleam-take-9-11"));
    check(stagePath() == stage.getFullPathName(), "completed picker callback reused");

    click(*panel,parentPick);
    auto hidden = callbacks[next++];
    panel->setVisible(false);
    panel->setVisible(true);
    hidden(root);
    check(stagePath().isEmpty() && outputPath().isEmpty() && !enabled(copySource), "hidden chooser callback survived");
    click(*panel,stagePick);
    auto afterClose = callbacks[next];
    panel.reset();
    afterClose(stage);
    check(stem.loadFileAsString() == "original audio sentinel" && !destination.exists() && clips.size() == 3,
          "handoff changed an original, created a copy, or copied implicitly");
    std::puts("PASS mounted recovery card: stage and sibling destination, literal copies, cancellation, stale/hide/destruction; no disk changes");
}
}

int main() try {
    juce::ScopedJuceInitialiser_GUI juce;
    verify();
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr,"FAIL %s\n",error.what());
    return 1;
}
