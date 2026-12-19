# Full-Wet recording handoff, isolated opt-in

The native macOS printed-recording host binds a per-open identity to the
exact input Take and writer. It promotes a full Wet archive only after
native stop and callback drain, before independently transferring the short
paired-readback evidence. Bridge admission requires the same opening object,
intent, close receipt, and current transport, permission, and selection. A
separate explicit export gesture arms the archive. There is no path fallback
and no change to the existing 180-second in-memory review.

A copied archive cannot publish after its owner retires it. The folder and
transport must additionally be checked/retired by the worker's caller.
Permission loss is acted upon when it is observed by the owner, not from
inside an audio callback. Clearing a selection doesn't delete recorded WAVs.

This branch has no new UI or CMake option enabled. A separate trial must set
both defines consistently in all native and app translation units.

From the repository root, for a controlled Linux/macOS POSIX fixture:

```sh
c++ -std=c++20 -O2 -pthread -I. -DVOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE=1 \
  -DVOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE=1 tests/mac_long_wet_bridge/main.cpp -o /tmp/vg-mac-long-route
/tmp/vg-mac-long-route
```

Fixture: synthetic input, real Take/writer/filesystem; 181 s + one frame,
byte-identical stereo Wet archive, independent optional short readback,
stale receipt/offset/open token, cancelled take, unconfirmed drain, and
permission revocation at the publication boundary. This is not an Apple SDK
build, microphone permission prompt, physical recording, or shipping package.
