# Windows same-executable microphone status: isolated JUCE proof

This panel presents only the Windows microphone capability status of the
running app. It has no record, permission request, device enumeration,
settings link, audio file, endpoint access, or IPC. It works without any
selected device. The scoped display label for the selected input is
informational: even Allowed is **not** the selected device's permission.

The future Windows rack host mounts
WinMicPrivacyPanel(WinMicPrivacyPanel::sameExecutableReader()) only behind
its own opt-in UI feature alongside the existing direction picker. Compile
the diagnostic implementation **into the same VoxGleam executable**,
with both VOXGLEAM_ENABLE_WINDOWS_MIC_PRIVACY_PRESENTER=1 and
VOXGLEAM_ENABLE_WINDOWS_MIC_PRIVACY_DIAGNOSTIC=1. An ordinary build has
neither opt-in; this proof does not touch the app target, shared CMake or
main.cpp. A separate helper process does not prove app identity.

The picker owner forwards only the current catalog revision, input row and
safe display label through followSelection on explicit selection changes.
Call invalidate at the beginning of refresh, on topology invalidation,
and when the host removes or hides the page. Forward the cleared selection
when the picker clears it. The panel never sets an input or output. No read
occurs at construction, mount, tab entry, refresh, or selection.
System checks cannot safely be force-stopped while inside the SDK: old
results are revoked and discarded, old work finishes off the UI thread,
and the same live panel doesn't launch another read concurrently.

Build this separate project against the pinned JUCE 8.0.8 checkout. The
fixture uses a real JUCE window with two injected capture devices, but no
native queries, device calls or app state. Run in an isolated Linux Xvfb
session. On Windows x64/MSVC, add
-DVG_VALIDATE_WINDOWS_SAME_EXECUTABLE_READER=ON for **compile/link only**
of the native bound provider; fixture code never calls it.

    cmake -S tests/desktop/windows_mic_privacy_panel_fixture -B build-mic-panel -DDOT_TEST_JUCE_SOURCE=/path/to/JUCE
    cmake --build build-mic-panel --config Release

Before any user-facing mount, separately and explicitly validate the same
app identity on Win10 22H2 and Win11 24H2+ (include the enterprise-denied
or unmanaged privacy-toggle states available to those machines): open and
switch devices with no query or prompt; click once with no device; inspect
Allowed/Denied/NotDeclared/UserPromptRequired/Unsupported/Unknown as
appropriate; refresh, close, or reenter while a check is pending without
late results or frozen UI. Never open a microphone as part of this test
and do not infer a device grant from the status. This isolated fixture
does not take the place of a physical recording acceptance run.
