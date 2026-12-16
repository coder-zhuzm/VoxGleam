# Desktop development checkpoint (not a release)

The next bundled validation starts only after the desktop wiring is reviewed and frozen. Keep verified main and the public site unchanged until new evidence lands. Candidate entry points: offline draft A/B and explicit trial feature copying; rack scene controls with explicit backup/restore; recording/output shows the closed route and never auto-arms. Native device candidates build behind independent compile-only gates. Experimental Mac bundle stays a separate build since it cannot include the smoke entry. No native audio route starts during CI or an ordinary application launch.

| Area | Freeze condition | Manual after build-only / synthetic coverage |
| --- | --- | --- |
| Core Audio | Exact physical device, verified format; separate connect and monitoring confirmations; closing must acknowledge and drain; normally disabled until native gate | R2 or another trusted interface: 44.1/48 kHz at 128/256 frames, deliberate disconnect while running, occupied device, hardware/direct vs software monitor, measured end-to-end latency |
| WASAPI | Exact endpoint lease; no default fallback; no inference of shared clock from container; opt-in silent probe only; bridge fails closed on over/underflow | Windows 10/11 device and driver matrix, separate clock/long-run drift, unplug, conflicts, granted microphone access |
| Rack and VST3 | Scene configuration, durable local recovery, exact module/class identity, owner-reported transport lock; no third-party auto-scan or auto-load | Selected authorized third-party plug-ins, editing, missing plug-in restart, latency compensation in target hosts |
| Recording and dual buses | Explicit destination / tracks and record intent, pre-monitor raw and aligned stems, fail-closed without approved route, no partial final publication | R2 and OBS routing, audio integrity when monitor is muted, stop then unplug, long real-device clock drift and media write failures |
| Offline advice | Real selected WAV revision, measured values and intentional copy only, apply/undo on offline draft, separate A/B files not prior exports; no model call | Optional production listening comparison with authorized dry voice; no external features sent without separate decision |
| Packaging | Local repeatable staging with pinned runtime, explicit dependency declarations, public artifacts are not enabled | macOS Frameworks load and signing/notarization; Windows clean install and VC runtime; Studio One 6 (including green Z) and bundled VST3 where authorized |

On the bundled pass, build once per OS on the approved standard runners and reuse those binaries and synthetic WAVs across checks. Combine failures in one fix list before rescheduling. A signature placeholder or a hash is not a verified signature.
