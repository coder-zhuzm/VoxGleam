# Separate output-only Timeline Workbench: host prerequisite

This slice does not mount a route or change any app/flags. The existing
file-only Workspace exposes copied clip descriptions and a metadata-only
review callback, not an authoritative absolute timeline selection/playhead,
serialized editor loan, readable Wet lease, independent lease cancellation,
or real reviewed output process slot. Turning on audio there by inventing
any of those would bypass a distinct trust boundary.

## Small eventual weave

1. The authoritative project Owner lends its exact current Editor and exact
   native Wet handles on the existing serialized owner worker. Derive the
   Project view, native rate and available absolute timeline extent from that
   owner. Native source adoption uses one approved native Lease and the real
   non-reused runtime take/lease IDs; preserve a distinct runtime stop state
   for each underlying lease. Retire it on revocation or replacement.
   File-only metadata, a pathname and the preview ticket are not this witness.
2. In a separate explicit output-only visit, create and enter the Session;
   pass nativeMedia a live NativeSources provider under the same owner. The
   bridge calls the existing native preview/current implementations, then
   passes only the same, already-owned per-source stop tokens. Existing
   Controls can reuse the aliasing auditionOwner plus existing UI queue
   adapter. Issue Choose only on an actual selection gesture; Session owns
   the one absolute SharedTimelineCursor shared with the already reviewed Route.
3. The future output profile supplies the existing exact Route and real
   reviewed output process slot, using that SharedTimelineCursor. The
   TransportPorts current() callback is a pure projection, not hardware
   enumeration. The seal() port must synchronously fence this visit's exact
   retained cookie on any caller thread without native stop or mutable GUI
   state access. There is no default output or mock lease in production.
4. Before mutating project/media/editor/visibility or advancing to a new
   graph, call the appropriate fence before publishing the replacement.
   Back/Hide/Close retires the visit permanently: retireNow() first (no native
   call), then enqueue service()/settle() on the owner while keeping the
   native route and executor alive. Do not hold the project lock if those
   methods call back into a projection which needs it. Only an explicit
   exact retry may release a quarantined close. Do not expose a second cursor,
   reuse the old workstation lifetime, or rely on destructor teardown.

## Isolated check

    c++ -std=c++20 -O2 -Wall -Wextra -Wpedantic -Werror -pthread \
      -I. -Icore/dsp/include tests/desktop/timeline_workbench_audition_session_fixture.cpp \
      -o /tmp/vg-audition-session
    /tmp/vg-audition-session

The synthetic route checks Prepare and stage are silent, an explicit seek
moves the common absolute cursor, explicit Play/Pause uses only the exact
route, edit/selection/navigation discard late work, and Back fences an
in-flight packet before exact close. Negative close quarantines until positive
retry. A metadata-only project is refused by the native media binder. This
does not exercise a mounted UI, native lease-backed Workbench projection,
physical playback, device enumeration, microphone, or signing.
