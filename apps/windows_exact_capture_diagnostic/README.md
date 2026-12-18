# Windows exact input diagnostic (separate developer executable)

Default off and not part of VoxGleam desktop, releases or installation. This source target is for a deliberate local engineering check on the Windows desktop, not an audio recorder.

- Use native Windows x64 Visual Studio 2022, CMake 3.22+, a Windows SDK with C++/WinRT headers, and JUCE at commit `d6181bde38d858c283c3b7bf699ce6340c050b5d`. From this repository root:

```powershell
cmake -S apps/windows_exact_capture_diagnostic -B build/windows-exact-diagnostic -A x64 -DVOXGLEAM_BUILD_WINDOWS_EXACT_INPUT_DIAGNOSTIC=ON -DVOXGLEAM_JUCE_SOURCE_DIR=C:/path/to/JUCE
cmake --build build/windows-exact-diagnostic --config Release
ctest --test-dir build/windows-exact-diagnostic -C Release --output-on-failure
```

- CTest runs only the separately linked synthetic view fixture. The native executable, built under `VGWindowsExactInputDiagnostic_artefacts/Release`, runs only when you start it yourself. No installer or artifact is published.
- In the foreground: explicitly refresh the input list, pick and confirm a current row, then click **请求应用麦克风权限**. When there is an eligible application-level receipt, a separate click on **测试已选接口** will query the application's permission again and test that exact selected interface. Either action may trigger a Windows system prompt. If the prompt takes the window out of the foreground the old view is invalidated; return and explicitly refresh/reselect, never auto retry. An unavailable or denied result is not permission to continue and may depend on the real user's Windows policy, original application/distribution identity or driver.
- Success is restricted to “the request for the selected interface returned an audio client, then released those references.” It does **not** prove hardware identity, device permission, a working stream, or future authority. No Initialize, Start, samples, device IDs in output, raw files or WAV. Do not test without agreeing to the possible Windows prompt.
- Closing or losing foreground withdraws the current selection. A close waits for the diagnostic's retained native operations; an OS prompt is not assumed canceled. A quiet or delayed callback does not establish permission or retirement. The diagnostic never automatically activates or retries.

The native target is compiled/linked, not run in CI. Actual permission dialog/focus, app identity and selected endpoints are unverified on target Windows desktops.
