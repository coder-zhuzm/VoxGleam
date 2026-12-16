# Windows x64 desktop clean-room (draft, not yet run)

This is a validation recipe, **not** a release, not automatic CI, and not a VST3/Studio One/R2 test. Nothing here installs software, touches live devices, uploads fixtures, publishes artifacts, or uses a personal device during development.

## Preferred clean room

Use a fresh, already licensed, booted Windows x64 machine/VM with VS 2022 C++ Desktop workload, Windows SDK, Git, CMake 3.x (JUCE compatible), and Python 3 on PATH. The isolated desktop and CLI run without cloud credentials. Use JUCE 8.0.8 and libebur128 1.2.6 official upstream checkouts; `cleanroom.ps1` verifies their pinned commits. If optional FFmpeg is already on PATH the offline test also checks its meter. Have commit/ref (or source archive SHA) ready for results.

```powershell
pwsh .\cleanroom.ps1 -Source .\VoxGleam -Juce .\JUCE -Ebur128 .\libebur128 -Scratch .\windows-check
```

To verify an actual native window, add `-Launch` only in an interactive isolated session. The app is started with one synthetic mono WAV path, polls for a real VoxGleam main window, and waits for clean close. This is just a window smoke; it does not claim clicked controls, playback, audio device, VST3 support, single-instance, file status, Windows 10 compatibility, or release readiness. Core tests and independent CLI verify actual nested JSON/blind level/peak/source immutability. Test executable/DLL hashes are printed, no archive is uploaded.

## Conditional GitHub fallback, not activated

`windows-cleanroom.yaml.example` is inert. After the project owner confirms included compute remains and the account is configured to stop on overage, a reviewer may copy it to `.github/workflows/windows-desktop-cleanroom.yml` and `cleanroom.ps1` to `scripts/windows-desktop-cleanroom.ps1`. Neither `push` nor pull requests trigger it. The separate manual dispatch checkbox is an explicit acknowledgement, **not** a budget enforcement mechanism. The job is limited to 25 minutes on standard `windows-2022`, uses read-only checkout with no persisted credentials, and has no artifacts, caches, or deployments. The default skips GUI launch on a potentially noninteractive CI runner; desktop window testing remains open.

Private GitHub Actions builds can incur charges after included compute is consumed; do not change privacy or billing status to make the test run. [GitHub Actions billing](https://docs.github.com/en/billing/concepts/product-billing/github-actions) · [Standard Windows runner labels and specs](https://docs.github.com/en/actions/reference/runners/github-hosted-runners). In the present cloud no licensed Windows VM, native runner, or verified free account entitlement is available, so no dispatch or purchase was attempted. Wine and MinGW are not substitutes for an MSVC build and a native run.

## What to log

Windows edition/build/MSVC/Windows SDK, desktop build path (not install), dependency commit/license, compile + CTest result, synthetic fixture SHA and blind validation, launched/visible/closed status. On failure, save the first error and separate tests expected to be blocked (runner window, device access, qualifying Studio One/R2 setup). Do not upload or record actual customer audio.
