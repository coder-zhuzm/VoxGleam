# Dedicated Mac output chooser and exact graph (not mounted)

The serialized Workbench output coordinator takes the **actual separately
approved output-only graph** (nonreused graph/session, exact workspace visit,
upstream stop). It never makes a graph grant from a device row or an idle
meter. Its own layered stop allows immediate retirement without a native call.

- Explicit Open or Refresh is the only call to the inventory port. Include
  built-in, stereo USB and stereo Bluetooth with the current matching native
  44.1/48 kHz rate. No default pick, input stream query, or aggregate/virtual,
  mono, ambiguous or wider-than-stereo output. Wider audio interfaces would
  need an explicit reviewed output pair/channel-map implementation later.
- Confirmation uses opaque list generation and row ordinal, not a name or
  same display label. Old rows, duplicate object/UID, and confirmed loss or
  replacement do not silently rebind. A valid compatible refresh can keep
  the already reviewed exact endpoint without changing its grant.
- Selection never begins audio. Revoke the old exact output before publishing
  the replacement. The native route can begin only downstream of existing
  owner Play, and must hold a still-current reviewed graph/row and exact
  pending cookie. A failed native close remains quarantined until confirmed
  exact drain; a newly displayed route cannot take its slot or auto-reopen.
- `Coordinator::sealForEdit()` synchronously blocks new native Begin and
  atomically seals the exact current callback, with no HAL call and no
  worker wait. Publish the updated editor/media view on its serial owner;
  only then and after positive exact drain call `resumeAfterEdit()`. This
  preserves the approved speaker but never starts it automatically.
  `Coordinator::retire()` permanently seals the visit instead.
- Compose `Bridge(coordinator->graph(), processGuard(coordinator))`, inject its
  real existing shared process slot into `CoreAudioOutput`, then use
  `routePorts(coordinator,nativeUnit)` with `SharedTimelineCursor`. The actual
  Workbench owner supplies current source/selection data, never a second
  cursor. Project `nativeUnit->invalidated()` or lost Coordinator selection as
  unavailable and run serialized Owner service so exact drain is attempted.

The guarded Apple inventory function is `nativeOutputInventory(stop)`. It may
read system device IDs solely after an explicit chooser review, asks each
device for output-scope shape only, and does not query microphone streams,
defaults, or run an Audio Unit. The exact selected UID/properties are checked
again by the native boundary on Play. Existing previews and CMake unchanged.

## Verification

```sh
c++ -std=c++20 -O2 -Wall -Wextra -Werror -pthread -I. -Icore/dsp/include \
  tests/desktop/timeline_mac_output_graph_fixture.cpp -o /tmp/vg-output-graph
/tmp/vg-output-graph
```

Linux fake inventory/SDK runs the actual Workbench, stereo route, native
lifecycle and shared process slot. It asserts named speakers/headset/interface,
no implicit enumeration/selection/start, wrong/old review, same-label exact
identity, cancel, non-permanent graph fence and full retire, quarantine before
positive exact drain, and no native start from chooser operations. It does not
query audio hardware. The Apple inventory ABI can be separately checked, with
no program linked or run:

```sh
xcrun clang++ -std=c++20 -arch arm64 -mmacosx-version-min=27.0 \
  -Wall -Wextra -Werror -fsyntax-only -I. -Icore/dsp/include \
  -DVOXGLEAM_ENABLE_MAC_TIMELINE_NATIVE_OUTPUT_SEAM=1 \
  tests/desktop/timeline_mac_output_inventory_compile.cpp
```

The optional standalone JUCE picker is in
`apps/desktop/timeline_mac_output_chooser.hpp` under
`VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_CONTROLS=1`. It merely supplies Open,
Refresh, row and Confirm/Cancel control events; no row is initially selected.
Bind `OutputChooser::Host` using the same serialized worker, or use
`chooserPorts(coordinator, queue, changedOnWorker)`. The notification only
projects state and can service an old drain; it must not start playback. The
caller may put it in a separate app; an ancestor hide cancels outstanding
chooser work, not a still-selected output or arbitrary audio path.

`tests/desktop/timeline_mac_output_chooser_mount_fixture.cpp` is an optional
standalone GUI probe: use that feature define, the same include roots, JUCE 8
and **only** `juce::juce_gui_basics`. Run that fixture alone with fake inventory,
not the real preview or Native SDK. It exercises actual accessibility button
gestures, no default pick even for a listed endpoint, exact Confirm, refresh
and cancellation. It does not link or invoke audio device APIs.
