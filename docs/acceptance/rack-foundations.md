# Rack foundations · acceptance

Verified source: [162dc74](https://github.com/coder-zhuzm/VoxGleam/actions/runs/49770602159). The shared workflow built once per OS. Windows x64: 24/24; macOS 27 arm64: 25/25; Linux Release: 25/25. The extra POSIX case detects a short disk write. Both native applications reopened the Chinese-relative-path project without changing the source or arming output. The JUCE Rack handler round trip kept the 576000-frame selection and output disarmed for disconnected and simulated occupied states.

- **Device:** read-only Windows enumeration found 0 capture / 0 playback endpoints; macOS found 2 / 2, no safe duplex candidate. Route, negotiation, stale callbacks, unplug and stop-failure tests use simulated endpoints. No native audio stream opened and no hardware was changed.
- **Scenes:** four slot state, exact plugin identity, atomic recovery and recording/stream locks; no third-party plugin host or scene UI.
- **Recording:** synchronized PCM24 stems, raw mono kept separate, queue/short write failures do not publish a partial take. Synthetic aligned input; no actual microphone, monitoring, drift correction or workbench recording.
- **Local suggestions:** strict JSON allowlist, preview, explicit apply and undo; no remote models or integration with the production workbench.

Separate work in progress is not on this release path. No install package, Studio One 6, Routist R2 or OBS validation.
