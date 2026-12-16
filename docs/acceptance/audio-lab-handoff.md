# Audio lab: remaining manual gate

This is a future lab checklist, not proof of hearing or a request to run it now. The regular build remains closed (Windows native SDK link only; optional Mac workspace read-only). An isolated lab configuration must preserve explicit consent, hardware-direct-off confirmation, fixed endpoint identity and no automatic fallback.

## What automated validation can cover

- Both native lab targets compile against the supported SDK while the production executable launches without touching input/output.
- Offline project reopen, scene archive, explicit trial-feature copying, and local A/B output stay independent of lab controls.
- Virtual clocks, bad buffers, invalid tickets, late callbacks, UI teardown, callback drain, bounded DSP output and stale-buffer suppression.
- Existing native SDK success is recorded separately; it does not certify a live lab route.

## Manual matrix after the lab candidate is built

| Test | Pass condition | Needed |
| --- | --- | --- |
| Select route | Exact USB interface and explicit input/channel shown. Duplicate/unknown/busy/denied stay closed. No default speaker switch or permission prompt | macOS 27 Apple Silicon and supported Windows x64 with Routist R2 |
| Connect muted → separate monitor confirmation | Turn hardware direct monitor off, start with headphones at low volume. The confirmed route stays muted until the separate monitor action. No Windows audible mode without measured stable per-leg clocks | Headphones, user approval, existing microphone permissions |
| Sample rate and block size | Record which 44.1/48 kHz and 128/256 combinations the driver actually supports. Refusal or safe disconnected state is expected on mismatch, never automatic format change | Versioned OS and driver, external card |
| Stop / unplug / contention | Silence after stop or removal, no old audio replay, no switching to default. Device is reusable only after close-and-drain acknowledgement; verify with replug/explicit new choice and Studio One occupying the device | Physical card, external Studio One process |
| Session safety | Page switch, close and Cmd-Q all require release. Unknown stop is visibly locked and cannot re-arm. No forced termination by the app | Actual driver; failure simulation separately |
| Listener latency | Compare hardware-direct and software monitoring with a measured loopback or capture; record rate, block and driver | Lab signal and permission to use it; plugin reported latency is not the result |

Keep Studio One 6 green-Z, OBS/dual separate clocks, third-party VST3, packaging and signing as independent acceptance rows. None are inferred from hearing one device in the lab.
