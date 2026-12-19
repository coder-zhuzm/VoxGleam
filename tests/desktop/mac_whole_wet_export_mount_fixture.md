# Whole-Wet preview: isolated mounted acceptance

The feature is OFF by default. Build a separate Apple Silicon preview with the
existing macOS 27 rack capture and paired review options and
`VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW=ON`. It has an independent bundle
identity; it does not alter the shipped app, mic privacy flow, or the 180 s memory
limit for paired playback. Short range/backing export remain separately optional.

In the preview, make an explicit dry/Wet recording and stop to save the pair.
Choose **另存整轨湿声…** and a new WAV in a local private folder. No loading or
playing the take is needed. The result is the complete stereo Wet written in the
current take, without backing, tail extension, loudness treatment or normalization.
No imported media, older session, failed take or saved path alone confers access.
While the save runs, the workspace still owns the take, with other audio operations
and departure blocked; choosing Back before confirming instead retires the chooser.

## Mounted synthetic fixture

Configure with `BUILD_TESTING=ON`, `VOXGLEAM_BUILD_DESKTOP=ON`, the pinned JUCE
source and `VOXGLEAM_BUILD_WHOLE_WET_EXPORT_GUI_FIXTURE=ON`. Build target
`VGMacWholeWetExportFixture`. Launch the fixture executable, not the preview app,
with an existing **empty private 0700 directory** on the local filesystem:

```sh
fixture_dir="$(mktemp -d)"
"$fixture_binary" "$fixture_dir"
```

The fixture injects no real capture hardware, opens no output, and simulates the
exact Save As result. It checks an actual mounted workbench, synthetic capture of
8,640,001 frames at 48 kHz (180 seconds + one frame), exact source/output PCM24
fingerprints and lengths, unchanged originals, refusal to replace an existing
file, explicit cancellation, disabled overlong preview, and a late file chooser
completion after Back. It does not confirm native input permission, CoreAudio
drivers, third-party devices, signing/notarization, or native chooser appearance.
