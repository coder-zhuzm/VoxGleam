# Bounded timeline Wet preview and selection export

The old take arrangement worker is deliberately single sealed Pair, with an
extent that contains all its cuts. The project editor is now multi-take and can
be reopened, so an explicit selection needs source-relative spans across
different authenticated Wet leases. This worker bridge uses the existing
Editor resolution rules and PCM24 mixer; audition and file export have separate size limits.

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
  resample, no current playhead/device changes; audition remains limited to 180 seconds. An explicit file save streams
  the selected range in blocks of at most 8192 stereo frames up to the
  standard RIFF size limit. A gap is silence, not a loop or a cut. No
  full-song stereo or WAV allocation; the final destination is not replaced.
  The owner must keep the explicitly reviewed local parent stable and serialize
  the live chooser check and publication. This is not a hostile-filesystem
  or power-loss guarantee.
- The native leased Wet host exercises this exact save worker with authenticated source reads. The separate opt-in audition preview supplies a pinned native destination transaction for the same bounded renderer; this is not an ordinary release.

From repo root on a supported local filesystem:

    c++ -std=c++20 -O2 -I. -Icore/dsp/include \
      tests/desktop/timeline_wet_window_fixture.cpp -o /tmp/vg-wet-window
    d="$(mktemp -d /tmp/vg-wet-window.XXXXXX)"
    /tmp/vg-wet-window "$d"

The fixture writes synthetic inputs and exercises one short WAV, a 180 s + 31 frame 48 kHz export (all PCM samples checked), and a simulated conflicting target. Allow about 120 MB free in temporary storage for staging and output. No audio device or source recordings needed.
