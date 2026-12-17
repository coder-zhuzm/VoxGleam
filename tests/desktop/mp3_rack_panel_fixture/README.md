# Standalone RackPanel preview fixture

This is a developer-only GUI proof. It uses an actual JUCE window and the
unaltered RackPanel render and completion callbacks, but supplies only a
synthetic picker and simulated MP3 transport in this one test translation unit.
The first fixture is a newly generated mono PCM WAV and uses the existing
WAV reader. No code in this directory is added to the desktop target or its
normal test build.

From the repository checkout, using the project's pinned JUCE 8.0.8
(`d6181bde38d858c283c3b7bf699ce6340c050b5d`) and your normal JUCE build prerequisites:

```sh
cmake -S tests/desktop/mp3_rack_panel_fixture -B /tmp/vox-mp3-rack-fixture \
  -DCMAKE_BUILD_TYPE=Release -DDOT_TEST_JUCE_SOURCE=/absolute/path/to/JUCE
cmake --build /tmp/vox-mp3-rack-fixture --target vg_mp3_rack_panel_fixture
xvfb-run -a /tmp/vox-mp3-rack-fixture/vg_mp3_rack_panel_fixture
```

On a Mac developer GUI session, omit `xvfb-run -a`; the fixture does not accept
paths or arguments. Verification asserts raster pixels, exact accepted preview
identity, and unchanged source bytes. It covers successful WAV and synthetic
stereo replacement, explicit Cancel against a late success, a simulated
transport deadline, a stale queued picker result, and leaving the rack before
a late success. The test invokes the real buttons' callbacks; it does not
claim to verify operating-system pointer dispatch or the native file chooser.

This is not a verification of MP3 decoding, an XPC helper, sandbox/signing,
process timeout, a production UI route, audio device ownership, or playback.

Native-only test: configure with `-DVG_NATIVE_MP3_RACK_FIXTURE=ON` on Apple Silicon macOS 27 and run `python3 -B tests/desktop/vg_mac_mp3_rack_runner.py /absolute/build/vg_mp3_rack_panel_fixture`. Stages hash-pinned synthetic inputs only. Runs the existing child supervisor and native MP3 decoder before painting the real RackPanel. Includes a bad signature, injected post-decode stall, explicit cancel, timeout, leave and stale simulated picker. No user media or devices.
