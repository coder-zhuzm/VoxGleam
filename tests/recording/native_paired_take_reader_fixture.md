# Native one-group paired verifier

Run from the repository root with a disposable local directory:

    tmp=$(mktemp -d)
    c++ -std=c++20 -Wall -Wextra -Wpedantic -Werror -O2 -I. -Icore/dsp/include \
      tests/recording/native_paired_take_reader_fixture.cpp -o "$tmp/read-proof"
    mkdir -m 700 "$tmp/synthetic"
    "$tmp/read-proof" "$tmp/synthetic"

On Linux, add -DVG_WRAP_PREAD -Wl,--wrap=pread to observe zero WAV reads on
authority failures, the maximum block size, and cancellation after exactly
three reads. The test creates its own synthetic signed PCM24 data and catalog
and uses live FD identities/birth times. No recording, device, or user folder.

The product must supply the exact directory granted by one explicit native
chooser plus an independently measured stable volume UUID for that descriptor.
A receipt, known folder path, catalog row or ephemeral mount device number
cannot supply that UUID. Both writer and verifier must encode the same UUID,
inode key (64-bit LE in the first octets; zero second half) and birth witness
(64-bit LE epoch seconds followed by 64-bit LE nanos). If the platform cannot
reliably provide these values, do not enroll or reopen.

verifyChosen pins only three literal names (pair.receipt, raw.wav, wet.wav).
It checks the bounded sidecar and the private independently trusted registry
before reading any RAW/Wet bytes; exact payloads are verified in 64 KiB blocks.
It has no path lookup fallback and follows no symlinks. The move-only Prepared
retains the original handles without exposing them. The serialized offline
adopt rechecks the authorized original chooser, named objects and independent
catalog row before the metadata callback; it can only approve once. Later
reobserve checks those same current identities without rereading audio. The
owner must retain its catalog and current-scope callbacks for the duration.
Keep all these I/O operations off capture/render/UI callback threads. Clear or
retire the owner scope on project exit, and do not silently renew a retired
source grant. This is source verification, not playback or recording access.

Still required on macOS: compile and run on arm64 with intended SDK, exercise
actual local APFS volume UUID and stable birth/identity across a process
restart, verify NoMaterialize + O_NOFOLLOW_ANY refusal and ACL/mode behavior,
confirm local APFS registry fsync receipts and keep both chooser and caller
default-off until independently verified. GNU pread wrapping is Linux only;
do not claim equivalent fault injection on Darwin based on this fixture.

## Worker Wet range

After the exact Gate adoption, Prepared::readWetRange returns original
little-endian packed PCM24, L/R interleaved, up to 8192 source-relative frames.
Keep the original trusted Store object, scope, choice handoff and registration
observation alive. Revalidate these on the worker, never on a render/device
callback. The range path reads only the held Wet descriptor and checks exact
registration and unchanged ordered pair before and after. It copies to the
caller only after this verification and never pads or extends a range.
The caller must independently commit the audition to its current owner
before handing any output to a player.

Linux pread wrapping additionally verifies byte-identical output at first,
last, and maximum-size ranges, no RAW read, actual positive-short reads with
and without completion, cancellation before completion, and same-byte native
file replacement after the physical read. No hardware or user audio.
