# Native saved capture provider fixture

Uses synthetic input metadata and four frames through the real recording bridge, writer, PCM24 snapshot provider, and JUCE message loop. Requires Apple Silicon macOS/APFS and the project-pinned JUCE checkout. No microphone, permission prompt, Finder chooser, product workspace, or installer involved.

```sh
cmake -S tests/desktop/mac_saved_capture_provider_fixture -B provider-fixture -DVOXGLEAM_JUCE_SOURCE=/path/to/pinned/JUCE -DCMAKE_BUILD_TYPE=Release
cmake --build provider-fixture --config Release --parallel 3
"provider-fixture/VGSavedCaptureProviderFixture_artefacts/Release/VoxGleam Saved Capture Provider Fixture.app/Contents/MacOS/VoxGleam Saved Capture Provider Fixture"
```
