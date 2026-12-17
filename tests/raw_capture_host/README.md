# Raw capture panel host binding

The host owns no workflow, capture worker, OS permission, device handle or file picker. It consumes `RawCapturePanel::Port` and calls one existing platform bridge. Mount on the JUCE message thread; call `tick()` at the bridge's specified cadence and call `unmount()` before leaving. Keep this instance and its bridge alive until `mayRelease()` is true. Retiring the view invalidates pending picker replies before the bridge cancels and drains; a receipt cannot restore the hidden view.

Inject only visible user actions: an input picker returning an offered row/channel, a chooser returning a user-selected and platform-verified local directory, navigation to system privacy settings, and the genuine Workbench exclusive transport lease. Input tokens, selected folder and fresh authorization are still checked by the platform owner; the host creates a unique-looking child name without probing/creating paths or trying a fallback. A stale picker result or extension of an old permission prompt never starts a take. Only a fresh Record gesture calls the lease provider. Windows can expose the same typed bridge method shape; COM application integration and the actual picker are outside this candidate.

```sh
cmake -S tests/raw_capture_host -B build/raw-host -DVOXGLEAM_JUCE_SOURCE_DIR=/absolute/path/to/pinned/JUCE
cmake --build build/raw-host --target VGRawCaptureHostFixture --config Release
ctest --test-dir build/raw-host -C Release --output-on-failure
```

Linux desktop tests can run under a dedicated authenticated Xvfb. The fixture pins the **existing Mac bridge** and injects symbolic system events and a fake backend. It will not launch an OS chooser or privacy dialog, initialize a physical input, capture sound or write WAV. It checks stale and invalid source/path replies, stale views, revoked/unknown lease, permission changing during acquisition, update-vs-start separation, drain quarantine, and callback lifetime. Requires the previously landed workflow and the exact independent panel and Mac bridge patches.
