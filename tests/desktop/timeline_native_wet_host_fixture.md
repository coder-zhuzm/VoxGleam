# Native leased Wet composition host

This unmounted worker adapter joins the existing native paired-read gate and
the bounded Wet window renderer. It takes already verified Prepared choices,
completes one-shot native adoption, and derives the stable binding from the
actual accepted seal. The containing Owner supplies non-reused runtime take
and lease IDs and a real current active scope. Each exact chunk read verifies
the original pinned native source and the live project/window/lease, then
converts packed interleaved signed PCM24 to its exact normalized float values
for the established mixer/writer. The adapter never accepts a source path,
auto-discovers media, starts playback, records, or changes files. Explicit
selection export uses the established exclusive writer; its private
destination and chooser generation remain a separate approval.

The eventual Workbench must call this on its own serialized, non-UI worker
and retain the authoritative selection lifetime after adoption. It must not
echo an old intent in the ObserveActive/ObserveExport callbacks. Only the
trusted owner constructs scope and approved source observations. Before
using the preview, run the current() worker check again and recheck the GUI
operation ticket when delivering the response. Product routing is not
mounted by this slice.

From repository root on a private local Linux filesystem or Apple APFS:

    c++ -std=c++20 -O2 -I. -Icore/dsp/include \
      tests/desktop/timeline_native_wet_host_fixture.cpp -o /tmp/vg-native-wet
    d="$(mktemp -d /tmp/vg-native-wet.XXXXXX)"
    /tmp/vg-native-wet "$d"

Linux can additionally compile with -DVG_WRAP_PREAD -Wl,--wrap=pread to verify
that preview reads three exact Wet regions, and zero RAW packets, plus that a
new window appearing just after a physical read drops the preview. The
fixture works only on its two generated paired takes, registry, and output
selection WAV. Existing capture proof still independently covers native
media adoption and boundary validation.

## Continuous registered Wet export (>180 seconds)

The optional mounted fixture case runs the real workspace Visit, pair verifier,
Owner, Wet reader and pinned exclusive save transaction. It creates *two*
registered PCM24 RAW/Wet pairs in an empty local 0700 directory. It exports
two trimmed, adjoining clips in reverse take order at a nonzero timeline start.
There are no silent gaps. Both source and reference WAVs are streamed, not
read into whole-file vectors. The independent reference compares **all**
8,688,054 stereo frames (181.001125 s at 48 kHz), the exact header and EOF.
Both sources must pass full native verification after the save as well.
Audition still rejects the long range. No source chooser UI, real devices or
user recordings are involved.

From the repository root on Linux or local APFS, allow at least 150 MiB in
the chosen test filesystem. For a disk performance measurement create the
empty fixture directory on the disk under test, not a RAM-backed temporary
filesystem. Use a fresh directory per run:

    c++ -std=c++20 -O2 -pthread -I. -Icore/dsp/include \
      -DVOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW=1 -DVG_TEST_MOUNTED_TIMELINE_PREVIEW=1 \
      tests/desktop/timeline_native_wet_host_fixture.cpp -o /tmp/vg-native-wet
    d="$(mktemp -d "$PWD/vg-wet-acceptance.XXXXXXXX")"
    /tmp/vg-native-wet --continuous "$d"

The timer covers only `Visit::saveWet`, including native source rechecks,
rendering, writes and final publication, but not input generation, initial
verification, destination selection or the reference comparison. Source
files were just written and checked, so results reflect warm file caches.
Peak RSS covers the *whole* fixture process (KiB), not isolated heap usage
or kernel page cache. These are observations, not cross-platform speed or
memory thresholds.

On Linux, optionally add `-DVG_WRAP_PREAD -DVG_WRAP_FSYNC -Wl,--wrap=pread
-Wl,--wrap=fsync` to the build above to count reads from the exact source
objects and calls to fsync on the independent catalog directory *during
saveWet only*. The wrappers call the real OS functions. Instrumented times
are not interchangeable with the normal timing. No directory synchronization
or source revalidation is skipped for the benchmark.
