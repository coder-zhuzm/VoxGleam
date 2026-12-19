# Explicit stereo audition route: device-free proof only

This new adapter connects the repaired Workbench audition owner and the
existing stereo Selection packet. It does not turn on a preview or change any
application, build flag, device inventory, driver or capture code.

- An actual Workbench Play capability, exact reviewed stereo **output** row
  (object, UID, data source, sample rate, and inventory generation), and a
  fresh matching exclusive graph/session/visit are all required. The route
  never discovers devices itself, takes input or default output, retries with
  a different row, converts to mono, or sets a hardware sample rate.
- The injected driver receives the exact reviewed row and retains a cookie
  with immutable PCM/Wet witnesses through confirmed stop, callback
  unregistration and drain. Its early open callbacks are unarmed. The route
  rechecks the graph and row after open and only then permits a packet.
- The common playhead `SharedTimelineCursor` has no separate preview clock.
  It reads one bounded offset cell while the route owns the write permit.
  On close it freezes that same absolute frame, never seeks to zero or
  restarts. Close seals the cell and positive detach requires the spent
  exact per-Play lifetime.
- Packet fill is speculative. Route/Wet/graph/caller authority is checked
  again at final commit. The shared cursor CAS and an exact revoke compete
  on the **same atomic cell**. A revoked callback never publishes a later
  frame or audio. Exact source/graph/endpoint stop witnesses signal only
  bounded atomic revocation; GUI ticket/play token states are polled.
  The native owner must still check the exact cookie's `maySubmit()` at
  output after a successful block. No claim about recalling frames already
  submitted to native hardware. During partial stop, preserve cookie and
  quarantine its cursor/route; do not fall back or reopen automatically.
- On any graph/output/visit change, invalidate the exact cookie before
  publishing the new authority. Publish `Route::invalidated()` as unavailable
  to the Workbench owner on its serialized graph/cursor service so it closes
  the correct driver. The owner retains the real exclusive slot until positive
  drain. The host must not discard the installed route/cursor during a failed
  drain or use another graph to evade quarantine.

## Check

```sh
c++ -std=c++20 -O2 -Wall -Wextra -Werror -pthread -I. -Icore/dsp/include \
  tests/desktop/timeline_stereo_audition_route_fixture.cpp -o /tmp/vg-stereo-route
/tmp/vg-stereo-route
```

The fixture traverses actual control intents, the repaired Workbench owner,
the canonical WAV renderer and stereo packet, and synthetic output/graph
ports. It covers explicit Play/Seek/EOF and frame values far above 32-bit
and double precision; wrong/missing reviewed output, graph/session changes,
partial open/close, spent revocation, and the old-cookie no-op after reopening.
A two-thread latch revokes the exact Wet source between packet fill and commit;
a separate graph revoke checks the last submission gate after commit.
It does not open hardware or verify audible output, physical stop latency,
hardware-buffer retraction, or an actual native profile mount.
