# Whole-Wet desktop worker (internal)

The source is a `LongWetArchive` from the original native paired writer. It is not a selected WAV, a path remembered by the app, the existing in-memory review Pair, an edited arrangement, or backing audio.

`NativeWorker::begin` is for actual completion of an explicit Save As gesture: pass the source frozen on press AND the source currently owned by the mounted host; require identical archive object and all four ticket fields, the same chooser revision, the descriptor-pinned folder and the actual active Workbench transport lease. Release the finished job on the UI owner. The worker cannot consult the UI or poll the UI-owned transport token. Any owner change must revoke it **synchronously before** invalidating its authority. A final short critical section orders this retirement against the native no-replace publish. A saved status means publication already won that ordering; a subsequent cancellation is not an undo.

The ordinary app has no entry to this contract, and no changes to its review/export duration. In particular, the 180-second check in `completed_vocal_pair.hpp` is intentional.

## Remaining mount work

1. `mac_raw_input.mm` has the actual writer and lease before `startPrinted`; this is where an opt-in archive can be bound. Seal only after the same successful native stop/drain/close, before the one-shot `takeEvidence` consumes the transfer. Propagate a separate sealed archive through `Recorder::Completed` and `mac_capture_bridge.mm`'s native `Backend::Result`. Never synthesize one from `wet.wav`.
2. Have the mounted Bridge positively associate the archive with its still-current saved generation and take, even if the short readback evidence does not exist. Leave/reselect/failed close/revocation invalidates that association. `VocalPairSummary` metadata does not authorize a read.
3. In `mac_vocal_pair_review_workspace.hpp`, add a separate explicit whole-Wet Save action from this grant, not from `readyToExport()` (which intentionally requires a fully loaded short pair). Acquire the same transport from `mac_raw_capture_workspace.hpp`, and gate competing review/capture/navigation until completion. Retire synchronously; `tick()` by itself isn't an authority signal.
4. Mount in a new opt-in native trial and validate that actual control, status, cancellation and window teardown before delivering it. This contract did not open CoreAudio or a picker.

## Standalone POSIX contract checks

From the repository root on Linux:

```sh
c++ -std=c++20 -O2 -Wall -Wextra -Werror -pthread -I. -Icore/dsp/include \
  apps/desktop/fixtures/long_wet_job_fixture.cpp -o /tmp/vg-long-job
/tmp/vg-long-job
c++ -std=c++20 -O2 -Wall -Wextra -Werror -pthread -I. -Icore/dsp/include \
  apps/desktop/fixtures/native_long_wet_worker_fixture.cpp -o /tmp/vg-long-worker
/tmp/vg-long-worker
/tmp/vg-long-worker --long
```

The first fixture injects a worker, including a retirement after its final optimistic liveness check. The second uses real pinned files, the native pair writer, a synthetic Take with known stereo print, the real writer-backed archive and the worker. It checks equal whole-file fingerprints, exact sizes, no replacement on a repeated destination and unchanged sources. It tests a seven-frame take and optionally 180 seconds + one frame at 48 kHz. No microphone, output device, public UI or release is exercised.
