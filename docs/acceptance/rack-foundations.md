# Rack foundations · acceptance

Verified source: [162dc74](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49770602159). The shared workflow built once per OS. Windows x64: 24/24; macOS 27 arm64: 25/25; Linux Release: 25/25. The extra POSIX case detects a short disk write. Both native applications reopened the Chinese-relative-path project without changing the source or arming output. The JUCE Rack handler round trip kept the 576000-frame selection and output disarmed for disconnected and simulated occupied states.

- **Device:** read-only Windows enumeration found 0 capture / 0 playback endpoints; macOS found 2 / 2, no safe duplex candidate. Route, negotiation, stale callbacks, unplug and stop-failure tests use simulated endpoints. No native audio stream opened and no hardware was changed.
- **Scenes:** four slot state, exact plugin identity, atomic recovery and recording/stream locks; no third-party plugin host or scene UI.
- **Recording:** synchronized PCM24 stems, raw mono kept separate, queue/short write failures do not publish a partial take. Synthetic aligned input; no actual microphone, monitoring, drift correction or workbench recording.
- **Local suggestions:** strict JSON allowlist, preview, explicit apply and undo; no remote models or integration with the production workbench.

Separate work in progress is not on this release path. No install package, Studio One 6, Routist R2 or OBS validation.

## Second validation batch

[Native Windows 27/27 and macOS 27 arm64 28/28](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49774796870); Linux 28/28. Native desktop builds, Chinese-path project reopen and disarmed Rack round trip passed. Synthetic scanner process faults/timeouts, separate monitor/stream buses, and the injectable HAL duplex contract passed. Linux only: the helper enumerated the project's own VST3 factory; the local suggestion panel passed native keyboard, clipboard and compact-layout tests in its separate fixture. This is not a security sandbox or a claim about third-party hosting. The real scanner worker is opt-in, currently Linux/Windows only, not loaded into the main UI. No actual audio device or model was used.

## Consolidated desktop validation

[Windows x64 35/35, macOS 27 arm64 36/36](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49784468059); Linux 36/36. Native projects and disarmed Rack round trips passed. Core Audio and the silent WASAPI target were compiled and linked against each native SDK; adapter smoke targets were not run and no audio stream was opened. Linux Workbench was operated with an actual native window and synthetic PCM: paste/review/apply, directory cancel and confirm, loudness-matched A/B output, selection invalidation, source modification rejection, and late completion. The prior blind session and export bytes stayed unchanged. Scene and take pages are wired; no native device authorization/lease is connected to recording or live output. Five-second feature and clock bridge checks use synthetic PCM or virtual clocks. No hardware, third-party runtime, physical latency, installer, DAW or OBS is certified.

## Device workspace validation

[Windows x64 35/35 and macOS 27 arm64 36/36](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49789614976); Linux 36/36 on `433775d`. The optional read-only native device workspaces compiled, and the synthetic native project/Rack round trips passed without opening a stream. The Windows WASAPI monitor lab linked but never started; the separate Mac live lab was not enabled or built as a live app. Linux also verified the explicit read-only suggestion CLI with a local synthetic file. The optional MCP executable was compiled only; it was not run or registered. Backing transport, dry/wet alignment and external stream ownership in this batch are source/compile contracts, not certification of audible playback, DAW latency or OBS. See the [remaining physical audio checks](audio-lab-handoff.md).

## Backing, routing and offline-host integration

[Windows x64 37/37, macOS 27 arm64 38/38](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49796808634); Linux 40/40 on `c78fd7c`. AIFF waveform decoding passed on all three with synthetic PCM; the opt-in FLAC decoder passed on Linux. The old project and disarmed Rack round trips remained independent. The fake Core Audio callback ran explicit WAV transport and drop/stop/drain cases; the real Apple SDK linked with the live lab off. The Linux isolated stopped graph loaded only a newly built first-party VST3; its 383-frame alignment test used an independent synthetic delay, not a DAW or hardware latency measurement. Native Apple Silicon VST3/AUv2 fixtures built and passed metadata inspection without plugin loading/registration; not host compatibility. A separate software run injected second-clock drift/dropout across a take and checked four PCM24 tracks. The update transaction tests used synthetic staged data only; they did not update an app. Real audio, OBS and Studio One remain unverified.

## Read-only format preview and software controls

[Windows x64 41/41](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49801168635), [macOS 27 arm64 42/42](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49800124073), Linux 42/42. The Apple Silicon fixture decoded synthetic AAC-LC in M4A and ADTS with waveform checks and no playback; the feature is opt-in. Windows linked both WASAPI monitor overloads but did not call either. Synthetic test endpoints demonstrate explicit backing Play and stop/drain safeguards, not live device behavior. The software output page defines read-only observation and a separate synthetic control contract. Loopback work is a preview parser and in-memory fixtures; no listener is enabled and nothing is applied to a project.

## Stopped Apple Silicon host and synthetic release evidence

[Windows x64 42/42 and macOS 27 arm64 44/44](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49802494291); Linux 43/43 on `9af7163`. Apple Silicon's isolated stopped graph loaded this build's first-party VST3 to run the actual offline graph and state round trip with a separate synthetic alignment stage. This does not validate AUv2 loading, third-party hosts, live latency, a physical audio device or a DAW. The optional Record/Output GUI built on Mac and Linux; its software lifecycle/transport tests are synthetic, and it did not enable a real input or stream. Windows compiled the backing-pane experiment without opening it or starting WASAPI; the native loopback adapter was compiled only, with no server started. Local ZIP reproducibility and read-only DMG readiness tests used synthetic files: they did not create a DMG, sign, install or publish a package.
