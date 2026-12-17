# Raw capture panel fixture

```sh
cmake -S tests/raw_capture_panel -B build/raw-panel -DVOXGLEAM_JUCE_SOURCE_DIR=/absolute/path/to/pinned/JUCE
cmake --build build/raw-panel --target VGRawCapturePanelFixture --config Release
```

Launch the resulting fixture executable in a visible desktop session (Linux: a dedicated authenticated Xvfb is sufficient). Pass `--checks` to run and quit. The test ports use symbolic paths and fake asynchronous permission, folder and transport receipts. No OS settings or permission dialogs, input or output device, files, or production capture components are used by the fixtures. The component is **not** registered in the production app.

The panel sends its published revision and an explicit intent only. A future host must revalidate permission, source identity and chooser result, own registration lifetime, and discard post-close or retired port callbacks. Component updates do not authorize or start capture. The two path fields are read-only and available for keyboard selection/copy.
