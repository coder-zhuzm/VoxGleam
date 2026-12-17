# Windows system microphone status in the device picker

This fixture opens the same Rack → 音频设备 workspace and default constructor used
by the Windows desktop. The opt-in test substitutes a fake system reader and a
fake catalog; it never runs a real query, enumerates hardware, starts a stream,
uses a helper executable or requests access. The normal host constructor is also
instantiated on both the default and SDK-enabled runs, without ever clicking its
diagnostic. A simulated Allowed result does not set a picker grant or open audio.

## Configure the private desktop build

After the direction picker is configured in `apps/desktop/CMakeLists.txt`, add:

```cmake
include("${CMAKE_CURRENT_LIST_DIR}/windows_mic_privacy_picker.cmake")
```

Use native Windows x64 MSVC 2022 and a Windows 10/11 SDK with the AppCapability ABI
header. Pass the following additional flags to the normal VoxGleam desktop
build (keep the independent Windows audio workspace and Live Lab OFF):

```text
-DVOXGLEAM_ENABLE_DIRECTION_DEVICE_PICKER=ON
-DVOXGLEAM_ENABLE_WINDOWS_MIC_PRIVACY_PRESENTER=ON
-DVOXGLEAM_ENABLE_WINDOWS_MIC_PRIVACY_DIAGNOSTIC=ON
```

With the final two flags OFF, there is no app-level status panel and no
AppCapability source linked to the desktop. Turning on just one fails
configuration. No native reader is invoked by construction, tab navigation,
device refresh, or changing selection. Only 检查系统权限 in this panel calls
the read-only system API for this exact desktop process. No device is needed
to read system status. Checking does not request permission, start recording,
change either selection, or confer authorization to a selected capture device.

## Synthetic verification

```powershell
cmake -S tests/desktop/windows_mic_privacy_picker_fixture -B build/win-privacy-picker -G "Visual Studio 17 2022" -A x64 -DDOT_TEST_JUCE_SOURCE=C:/path/to/JUCE -DVG_VALIDATE_WINDOWS_SAME_EXECUTABLE_READER=ON
cmake --build build/win-privacy-picker --config Release --target vg_windows_mic_privacy_picker
# Optional in a disposable desktop, only fake actions:
& ./build/win-privacy-picker/Release/vg_windows_mic_privacy_picker.exe
```

Repeat in a separate build directory with the validation flag OFF for the
production-default constructor. On Linux use Ninja, the pinned JUCE 8.0.8
checkout, the validation flag OFF and a disposable display.

The GUI proof covers default-off vs deliberate mount, Analysis-release guard,
no implicit reads, no hardware needed, capture-only selection context, a fresh
Denied result, output change left alone, actual picker refresh and explicit
topology invalidation, cancellation before leaving, and a late reply ignored
without waiting to exit. It does not turn a picker refresh into permission
probing or open a recording route.

## Manual OS matrix (only if separately authorized)

On a private Windows 10 22H2 and Windows 11 24H2+ desktop, use the **same**
opt-in unsigned desktop EXE; without selecting or refreshing any device,
navigate Rack → 音频设备 → 检查系统权限. In separately agreed system-policy
states (allow, deny, and enterprise policy when available), note only OS build,
app build and normalized status. Confirm no prompt / recording indicator /
stream. If denied, unsupported, or unknown, do not try another mechanism.
Switch to the classic rack and back, or close mid-check: late results must
not reappear, and opening the application must not have queried first.
Do not change privacy settings without approval; CI does not run this matrix.
This tests the actual executable's status and not granted recording, audio I/O,
or AppContainer/MSIX policy. A diagnostic built or run as a separate executable
is not evidence for a VoxGleam release.
