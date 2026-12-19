# Explicit Workbench Wet audition handoff (not mounted)

This new adapter joins the opt-in selected-window JUCE controls to a serialized
owner. It does not add a device implementation, native file access, a new
Workbench entry, or an output picker. It never uses the system default route.
Current product, previews and build options are unchanged.

## Authoritative wiring

1. The product's timeline owns an explicit absolute selection, one integer
   playhead, and fresh project/editor/media/selection generations. The
   independently authorized output owner supplies a stable output grant
   (exact endpoint, enumeration, rate, and revocable lifetime). `Live` is
   a projection of those owners, not values inferred from the rendered WAV.
2. On the same executor as the timeline editor/verified native leases, use
   `timeline_native_wet_host::preview` and `::current` for the owner ports.
   `render` produces canonical stereo PCM24; `stage` checks that exact buffer
   and the full live Wet lease proof on the worker. The native lease owner also
   supplies one independently revocable runtime witness per exact Wet lease, in
   Authority order. The worker verifies their identity; the route polls these
   tokens, so source revocation silences even without a view/selection change.
   Do not mint witnesses from view generations or repeated digest observations.
   Stage has no route or seek side effect and grants no file output permission.
3. `controls(owner, queue, paintOnGui)` supplies the JUCE component's callbacks.
   The caller provides a weak-lifetime paint callback that refreshes the mounted
   controls; asynchronous stage/play/pause replies cannot retain the page.
   Call owner service and refresh on authoritative project, source, selection,
   visibility, cursor or endpoint changes. Seek writes the **same** timeline
   cursor; the adapter never has a separate transport clock.
4. Only Play calls the explicit route port after current exact source, output,
   and displayed integer frame checks. Render tickets and actual button
   gestures are monotonically consumed once; rejected Play cannot be retried
   by restoring the cursor, and an old Play cannot restart after Pause.
   The route's callback owner must retain
   the immutable `Playback`, honor its revocation and stop at the half-open
   window end. No looping, downmix to a mono audition lane, or default device
   fallback. Pausing closes just this exact route without rewinding.
5. Cancel/hide discard exact scope; Back/Close calls `Owner::deny()` immediately
   then schedules serialized `service()` while both owners still exist.
   A failed or incomplete drain keeps authorization revoked, retains the
   immutable payload/route, and blocks reuse. Only explicit exact close retry
   can clear quarantine. Do not dispose the product's native route owner until
   positive stop/disposal/drain; no claim on audio already queued to hardware.

## Remaining production blocker

At VoxGleam main `6b9be95`, the file-only Timeline Preview explicitly rejects
the audio/device profiles. Its current `mac_timeline_project_controller::Workspace`
has no common playhead or exact output selection. Existing
`MacAnalysisOutput` consumes mono `ClipSet` lanes with a relative cursor and
its Analysis Workbench may rewind at end. `mac_pair_output` consumes sealed
single-take `Pair` objects, not rendered stereo multi-clip windows. Neither is
a safe adapter for this payload as-is.

Next attach point: a separately approved output-only profile must provide the
real workspace's shared absolute selection/playhead, independently revocable
runtime native Wet lease witnesses, and an explicitly reviewed stereo byte
transport on the existing exclusive process slot/positive drain contract. Compose the ports inside the dedicated `Workspace` at its existing
serialized owner boundary; keep the file-only/recording builds unchanged.
Do not route this through Analysis's `ClipSet` or relax its build conflicts.

## Offline check

```sh
c++ -std=c++20 -O2 -Wall -Wextra -Werror -pthread -I. -Icore/dsp/include \
  tests/desktop/timeline_workbench_audition_owner_fixture.cpp -o /tmp/vg-audition-owner
/tmp/vg-audition-owner
```

The test uses real in-memory multi-clip Wet rendering and verifies exact
stereo samples/gaps with a fake output owner. It covers absolute frames beyond
double precision, silent staging, modified buffers, replaced exact leases, stale
frame during recheck, exclusive end, cancel/hide/close, failed drain quarantine,
independent lease revocation with unchanged timeline, captured Play replay
after Pause and after a prior rejection, spent render tickets, and exact output
revocation including during stage and start. It does not
validate real device enumeration, driver callbacks, or audible output.
