# Windows staged PCM24 WAV fixture

This Windows-only adapter exists only with the fixture compile definition. It hands one sink directly to the existing raw Take. The latter still owns sample selection, quantization, serial frame validation, stop boundary, and positive stream/callback drain. No new user capture is enabled. The regular mono and stereo writers use the same unmodified PCM24 header byte layout.

The fixture uses a disposable private local directory and synthetic mono/stereo samples. It verifies exact raw lane, header/size/padding, receipt and entire byte parity independently against known mono/stereo bytes. It also checks missing Stop boundary, unknown drain, destination liveness withdrawal, normal source revocation and an existing `raw.wav` arriving after Stop. A committed take is never undone.

The isolated adapter checks injected liveness again after native Flush and immediately before admitting the one rename, with a deterministic test at that boundary. A withdrawal after admission cannot recall the OS operation. The injection is not a production lease or concurrent directory-owner binding. Nothing connects this to the Windows chooser/app-microphone permission, issues a writable capability from the read-only directory observer, opens audio, or publishes a take directory. Those integration and real-device gates remain.

```powershell
cmake -S tests/windows_staged_raw_sink -B build-vg-staged-sink -A x64
cmake --build build-vg-staged-sink --config Release
ctest --test-dir build-vg-staged-sink -C Release --output-on-failure
```
