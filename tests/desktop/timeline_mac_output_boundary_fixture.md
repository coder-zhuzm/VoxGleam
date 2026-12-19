# Mac Timeline: native output-only seam, not mounted

This directory exercises the actual Workbench owner, stereo route, and native
boundary against a **fake** HAL. The Apple SDK binding is separately guarded by
`VOXGLEAM_ENABLE_MAC_TIMELINE_NATIVE_OUTPUT_SEAM=1` and is not compiled or
invoked by the existing product. No device, recording, default route, or
microphone logic is part of the Linux fixture.

## Exact output and positive close contract

- A reviewed output row plus the current graph/session and an independent,
  real existing process-output slot are required. The `Acquire` port must
  pass only the actual corresponding process-slot capability, tied to the
  same reviewed row and callback cookie. No placeholder slot, dummy Analysis
  source or sealed-pair conversion is accepted as production wiring. Keep the
  sole lease across startup, partial failure, hotplug and native drain.
- The Apple binding reads only the supplied AudioObject's UID, liveness,
  exact **output** channel/source shape, supported transport, native rate and
  hog status. It does not call the bidirectional inventory enumerator,
  consult any default, probe input streams, set hardware rate or open input.
  It disables AUHAL input bus 1 before enabling output bus 0 and binding the
  specific previously checked AudioObject. The stereo app-side format is
  written to input scope of **output bus 0**, not the microphone path. It
  verifies both AU I/O directions, bound output object, and paired planar
  native float32 format before and after start.
- Early unarmed and EOF callbacks for a current cookie zero both native output
  planes and report successful silence. A malformed ABI shape returns an
  actual parameter fault; an expired numeric cookie is rejected separately,
  without touching the buffers of a new unit. The last native submission
  gate checks route/source/lease/cookie authority. No claim of retracting a
  committed packet or data already in a hardware queue.
- Revocation silences the old route before native stop, never redirects the
  old callback. Once native stop is positive (or start was never attempted),
  seal exact numeric callback admission. Wait for all already-entered thunk
  pins **before** removing listeners, uninitializing, detaching, or disposing
  the unit. The Apple thunk holds one pin across the entire native buffer
  list, callback rendering and action flags, not just internal PCM filling.
  Its raw ABI pointers and flags are never read on closed/stale admission.
  The slot and data are retained until both idle and exact teardown positive.
  Denied stop/teardown or a still-entered callback quarantines without
  waiting on the real-time thread, and only explicit close retry finishes it.

Apple references: [AUHAL bus direction and explicit device selection](https://developer.apple.com/library/archive/technotes/tn2091/),
[AUHAL EnableIO](https://developer.apple.com/documentation/audiotoolbox/kaudiooutputunitproperty_enableio?language=objc),
[exact listener unregistration](https://developer.apple.com/documentation/audiotoolbox/audiounitremovepropertylistenerwithuserdata%28_%3A_%3A_%3A_%3A%29),
and [silence flag semantics](https://developer.apple.com/documentation/audiotoolbox/audiounitrenderactionflags/unitrenderaction_outputissilence).

## Verify without a device

```sh
c++ -std=c++20 -O2 -Wall -Wextra -Werror -pthread -I. -Icore/dsp/include \
  tests/desktop/timeline_mac_output_boundary_fixture.cpp -o /tmp/vg-mac-output-boundary
/tmp/vg-mac-output-boundary
```

The fake SDK asserts strict output setup/teardown order, exact UID replacement,
absence of an actual slot grant, correct two-plane audio/silence, stale and
malformed callbacks, no rewind at EOF, lost identity during open, listener
removal failure and exact retry, process-slot revocation, and a second thread retained across both the
speculative output and final ABI flag phases. Positively stopped native
resources are not detached/disposed until that full-thunk pin exits.

On macOS Apple Silicon with the target SDK, compile the ABI seam without
linking an executable or invoking any Audio Unit methods:

```sh
xcrun clang++ -std=c++20 -arch arm64 -mmacosx-version-min=27.0 \
  -Wall -Wextra -Werror -fsyntax-only -I. -Icore/dsp/include \
  -DVOXGLEAM_ENABLE_MAC_TIMELINE_NATIVE_OUTPUT_SEAM=1 \
  tests/desktop/timeline_mac_native_output_sdk_compile.cpp
```

## Remaining product/physical acceptance

The existing `ProcessOutputSlot` deliberately only permits its mono Analysis
or sealed Pair friends to claim it. Its real owner needs the smallest reviewed
addition to issue this exact native output capability (not another mutex or
dummy transport). Add a separate output-only profile around the Workbench's
current reviewed output, serialized graph and shared playhead; keep file-only,
ordinary desktop and recording profiles unchanged. Synchronously seal the
exact route before publishing GUI owner/selection or graph replacement; do
not rely only on GUI stop-token polling to claim atomic cursor freeze. Keep
the output owner alive when cleanup fails.

After compile-only proof and that opt-in product hookup, physical acceptance
must verify explicitly selected built-in/stereo USB/Bluetooth routes, no
fallback or mic activity, 44.1/48 kHz matching, audible left/right independence
and silence, unplug or rate change during playback, pause/resume, exclusive
end, and positive listener/stop/drain behavior for actual HAL drivers.
The worst-case selected-source witness scan on each callback has not been
benchmarked. No claim about physical output latency or hardware-buffer drain.
