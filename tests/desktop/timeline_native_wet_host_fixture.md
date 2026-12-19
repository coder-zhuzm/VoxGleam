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
