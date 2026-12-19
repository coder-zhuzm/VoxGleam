# Selected-window Wet audition controls (opt-in)

The UI remains standalone under
`VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_CONTROLS=1`; no desktop flags, targets,
recording route, or application startup behavior are changed. The panel has no
audio device, file chooser, path, or output creation. It uses the precise
half-open absolute timeline selection, not a take-relative clip range. All
coordinates remain integer frames, including the host's one shared playhead.

## Owner contract

- Mount only with a real selected-window generation and existing, independently
  approved transport. Constructing, showing, refreshing, or preparing the
  controls cannot start an output device. Never select a system fallback.
- Supply a lightweight message-thread projection of the exact window, native
  rate, playhead and installed state. Call `Controls::refresh()` when these
  change. A render/transport error is never treated as an installed state.
- The render port enqueues `timeline_wet_window::preview` with the exact ticket
  and live Observation on the serialized source owner. The completion may
  come from that worker; the component posts it to JUCE and dereferences its
  SafePointer on the message thread only.
- Staging is silent and leaves the shared playhead unchanged. Before publishing
  `ready`, the transport side checks the stop token, selected window/rate and
  the result's full `Authority::current` on the source owner, including editor
  and every exact Wet lease. It receives WAV bytes, never a path or grant.
  A race after the callback must still be checked by the owner before
  installing, seeking or playing. Ports should be nonblocking and must not
  spin a nested GUI event loop. No blocking cancellation callbacks.
- Seek is a distinct, silent move to the selected start (allowed once ready).
  Play never snaps the cursor into the selection. At button invocation Play
  verifies the last painted frame against the fresh projection. The transport
  then rechecks that this same frame is current and inside the window before
  starting on the approved transport. Every actual gesture has a monotonic
  ID for its ticket; owner consumes it once even when refused. Painting or
  queueing a refresh cannot mint a gesture. Pause preserves that cursor. Playback
  stops at the exclusive end, with no looping or route replacement.
- Cancel, hide, unmount, or changed exact selection invalidates the ticket
  immediately. Discard releases only the exact request; it cannot pause
  unrelated work. The owner must ignore a late render, stage, or play after
  revocation even if already queued.

## Verification

Pure synthetic C++20 (no files or native devices used by the tests):

```sh
c++ -std=c++20 -O2 -Wall -Wextra -Werror -pthread -I. -Icore/dsp/include \
  tests/desktop/timeline_audition_intent_fixture.cpp -o /tmp/voxgleam-audition-intents
/tmp/voxgleam-audition-intents
```

For the mounted probe, add a temporary standalone JUCE GUI target, linking
ONLY `juce::juce_gui_basics`, and compile
`tests/desktop/timeline_audition_controls_mount_fixture.cpp` with the opt-in
definition and include roots above. Run that fixture only (not Workbench or
Recorder). It uses real GUI buttons/accessibility, an offline PCM renderer on
a synthetic worker, and a mock transport, validating silent mount/stage,
separate positioning and playback, stale playhead/media, cancellation,
hide/reopen, and a queued completion after component disposal. It does not
validate real device availability, filesystem reading, or audible output.
