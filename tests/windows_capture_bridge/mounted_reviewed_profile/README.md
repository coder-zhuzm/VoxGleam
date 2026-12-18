# Windows reviewed engineering mount

This standalone engineering fixture is default-off, unbundled, and not reachable in the regular VoxGleam client. It mounts the actual reviewed JUCE Host from a visible Home route with a permanent synthetic/no-recording banner. The fixture creates two disposable test directories; explicit buttons choose only those directories. The same rooted NTFS directory and opaque empty-at-observation receipt are used to validate the selected path before it reaches the Host. It does not open an Explorer chooser, access user folders, acquire AddFile authority, or recheck empty status continuously.

Devices, format and permissions are synthetic. The review-only adapter cannot produce a capture port, even if a call is tried; the Host receives no exclusive-control service and never enables Start. There is no OS permission, activation, audio, WAV, bundled output or installation. The real Windows permission and recording gates are untouched.

```powershell
cmake -S tests/windows_capture_bridge/mounted_reviewed_profile -B build-mounted-profile -A x64 -DVOXGLEAM_BUILD_WINDOWS_REVIEWED_ENGINEERING_PROFILE=ON -DVOXGLEAM_JUCE_SOURCE_DIR=C:/path/to/pinned-JUCE
cmake --build build-mounted-profile --config Release
ctest --test-dir build-mounted-profile -C Release --output-on-failure
```

The native test drives actual mounted controls, distinct explicit navigation, late files appearing before the directory review, a genuinely approved empty temporary directory, withdrawal of a pending chooser on Back, and a fresh remount.
