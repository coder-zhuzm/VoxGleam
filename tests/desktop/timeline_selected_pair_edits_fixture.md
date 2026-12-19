# Optional timeline clip editing acceptance

This uses the existing `VOXGLEAM_ENABLE_MAC_TIMELINE_PROJECT_PILOT=ON` Mac
build. The default desktop remains unchanged. In the isolated project
workspace, confirm a linked pair, create or open the clip project, then choose
a numbered clip. Frame coordinates are on the timeline (not seconds): the
trim start is inclusive and the end is exclusive. Splitting and trimming
preserve absolute placement of other clips. Undo affects only the current
workspace lifetime. Save As is still explicit and writes only new `.vgedits`
metadata. None of the editing commands change WAV files, playback, or routing.

## Native owner test (Linux or Apple Silicon)

From the repository root, on the supported native filesystem:

```sh
c++ -std=c++20 -O2 -pthread -I. -Icore/dsp/include \
  tests/desktop/timeline_selected_pair_edits_fixture.cpp \
  -o /tmp/vg-selected-pair-edits
d="$(mktemp -d /tmp/vg-test-edits.XXXXXX)"
/tmp/vg-selected-pair-edits "$d"
```

The directory is used only for a synthetic sidecar. The fixture tests a real
serial Owner, synthetic provenance on a worker, stale gestures (including a
different workspace with an equal project/edit revision), lease revocation,
stop on retirement, and explicit save/reopen.

For the visual control regression, compile
`tests/desktop/timeline_clip_edit_controls_mount_fixture.cpp` as a separate
JUCE app with project root, core/dsp/include, and pinned JUCE headers linked to
`juce::juce_gui_basics`, C++20, and
`VOXGLEAM_ENABLE_MAC_TIMELINE_PROJECT_CLIP_CONTROLS=1`. Run without arguments in
a graphical session. It uses no WAVs, devices, dialogs or user data.
