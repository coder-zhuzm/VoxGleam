# Bounded timeline Wet preview and selection export

The old take arrangement worker is deliberately single sealed Pair, with an
extent that contains all its cuts. The project editor is now multi-take and can
be reopened, so an explicit selection needs source-relative spans across
different authenticated Wet leases. This worker bridge uses the existing
Editor resolution rules, render limit, PCM24 mixer and exclusive WAV writer.

- Input: a serialized active workspace/Editor instance, editor revision, media
  generation, explicit selection ID, and fresh exact Wet lease for each
  confirmed take. The lease supplies a bounded ReadWet of immutable printed
  stereo data; caller checks its exact filesystem/source identity during each
  read. The bridge cannot find files or derive authority from metadata.
- Output: in-memory preview scoped to that selection, or an explicitly checked
  new local WAV from a fresh render and independent destination chooser. The
  owner must serialize the final comparison/publication against mutation and
  recheck the preview authority before presenting an asynchronous result.
- Semantics: preserve gaps as silence, clip contributions to the selected
  half-open timeline interval, keep native 44.1/48 kHz, no backing, no
  resample, no current playhead/device changes; 180 seconds maximum per window.
  Only the replacement-free existing writer touches the explicit output path.
- This is not mounted in the app. native_paired_take_reader::Prepared still
  returns independently verified metadata only; a separate native exact Wet
  read capability plus Workbench UI/transport wiring is required for users.

From repo root on a supported local filesystem:

    c++ -std=c++20 -O2 -I. -Icore/dsp/include \
      tests/desktop/timeline_wet_window_fixture.cpp -o /tmp/vg-wet-window
    d="$(mktemp -d /tmp/vg-wet-window.XXXXXX)"
    /tmp/vg-wet-window "$d"

This creates only synthetic inputs and one verified new WAV in that directory.
