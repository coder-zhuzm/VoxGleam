"""Run the existing D7 JUCE dialogs on a disposable graphical host (no model or clipboard).

Use the already-built VGSuggestionSaveFixture, not the product app.
Run with --disposable-gui --preflight-only to check runner eligibility without a build.
Run with --disposable-gui /path/to/fixture to drive its own buttons and file dialogs.
On macOS point to the executable inside the .app. On Windows use the .exe.
Exit 77 means the runner has no eligible display, not a passing UI test.
"""
import argparse
import ctypes as ct
from ctypes import wintypes as wt
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


def windows_desktop() -> bool:
    kernel = ct.WinDLL("kernel32", use_last_error=True)
    ui = ct.WinDLL("user32", use_last_error=True)
    kernel.ProcessIdToSessionId.argtypes = [wt.DWORD, ct.POINTER(wt.DWORD)]
    kernel.ProcessIdToSessionId.restype = wt.BOOL
    session = wt.DWORD()
    if not kernel.ProcessIdToSessionId(os.getpid(), ct.byref(session)) or not session.value:
        return False

    # A disconnected session can still provide OpenInputDesktop. Require
    # WTSActive first; only request its connection state, no user/session data.
    wts = ct.WinDLL("wtsapi32", use_last_error=True)
    wts.WTSQuerySessionInformationW.argtypes = [
        wt.HANDLE, wt.DWORD, ct.c_int, ct.POINTER(ct.c_void_p), ct.POINTER(wt.DWORD)
    ]
    wts.WTSQuerySessionInformationW.restype = wt.BOOL
    wts.WTSFreeMemory.argtypes, wts.WTSFreeMemory.restype = [ct.c_void_p], None
    state, size = ct.c_void_p(), wt.DWORD()
    try:
        if not wts.WTSQuerySessionInformationW(None, session, 8, ct.byref(state), ct.byref(size)):
            return False  # WTS_CURRENT_SERVER_HANDLE + WTSConnectState.
        if not state or size.value < ct.sizeof(ct.c_int) or ct.cast(state, ct.POINTER(ct.c_int))[0] != 0:
            return False  # WTSActive.
    finally:
        if state:
            wts.WTSFreeMemory(state)

    kernel.GetCurrentThreadId.argtypes, kernel.GetCurrentThreadId.restype = [], wt.DWORD
    ui.GetProcessWindowStation.argtypes, ui.GetProcessWindowStation.restype = [], wt.HANDLE
    ui.GetThreadDesktop.argtypes, ui.GetThreadDesktop.restype = [wt.DWORD], wt.HANDLE
    ui.OpenInputDesktop.argtypes, ui.OpenInputDesktop.restype = [wt.DWORD, wt.BOOL, wt.DWORD], wt.HANDLE
    ui.CloseDesktop.argtypes, ui.CloseDesktop.restype = [wt.HANDLE], wt.BOOL
    ui.GetUserObjectInformationW.argtypes = [wt.HANDLE, ct.c_int, ct.c_void_p, wt.DWORD, ct.POINTER(wt.DWORD)]
    ui.GetUserObjectInformationW.restype = wt.BOOL

    def name(handle) -> str:
        buffer = ct.create_unicode_buffer(128)
        length = wt.DWORD()
        if handle and ui.GetUserObjectInformationW(handle, 2, buffer, ct.sizeof(buffer), ct.byref(length)):
            return buffer.value.casefold()
        return ""

    if name(ui.GetProcessWindowStation()) != "winsta0":
        return False
    if name(ui.GetThreadDesktop(kernel.GetCurrentThreadId())) != "default":
        return False
    desktop = ui.OpenInputDesktop(0, False, 1)  # DESKTOP_READOBJECTS; no input injection.
    if not desktop:
        return False
    try:
        return name(desktop) == "default"
    finally:
        ui.CloseDesktop(desktop)


def mac_desktop() -> bool:
    cg = ct.CDLL("/System/Library/Frameworks/CoreGraphics.framework/CoreGraphics")
    cf = ct.CDLL("/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation")
    cg.CGSessionCopyCurrentDictionary.argtypes, cg.CGSessionCopyCurrentDictionary.restype = [], ct.c_void_p
    cg.CGMainDisplayID.argtypes, cg.CGMainDisplayID.restype = [], ct.c_uint32
    cg.CGDisplayIsOnline.argtypes, cg.CGDisplayIsOnline.restype = [ct.c_uint32], ct.c_int
    cf.CFRelease.argtypes, cf.CFRelease.restype = [ct.c_void_p], None
    session = cg.CGSessionCopyCurrentDictionary()
    if not session:
        return False
    cf.CFRelease(session)  # No identity or session data read or logged.
    display = cg.CGMainDisplayID()
    return bool(display and cg.CGDisplayIsOnline(display))


def desktop_ok() -> bool:
    if sys.platform == "win32":
        return windows_desktop()
    if sys.platform == "darwin":
        return mac_desktop()
    if sys.platform.startswith("linux"):
        # Only the project's isolated authenticated loopback Xvfb pattern.
        return bool(re.fullmatch(r"127\.0\.0\.1:[1-9][0-9]{0,3}", os.environ.get("DISPLAY", "")) and
                    Path(os.environ.get("XAUTHORITY", "")).is_file())
    return False


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--disposable-gui", action="store_true",
                        help="Explicitly confirm this is a disposable graphical environment, never a user's desktop.")
    parser.add_argument("--preflight-only", action="store_true")
    parser.add_argument("fixture", type=Path, nargs="?")
    args = parser.parse_args()
    if not args.disposable_gui or args.preflight_only == (args.fixture is not None):
        parser.error("require --disposable-gui and exactly one of --preflight-only or a fixture executable")

    try:
        ready = desktop_ok()
    except (AttributeError, OSError):
        ready = False
    if not ready:
        print("D7_NATIVE_DIALOGS_SKIP: no suitable interactive display")
        return 77
    print("D7_NATIVE_DIALOGS_PREFLIGHT_OK", flush=True)
    if args.preflight_only:
        return 0

    fixture = args.fixture.resolve()
    if not fixture.is_file():
        print("D7_NATIVE_DIALOGS_FAIL: fixture executable absent", file=sys.stderr)
        return 1
    with tempfile.TemporaryDirectory(prefix="voxgleam-d7-native-") as directory:
        root = Path(directory).resolve()
        try:
            run = subprocess.run([str(fixture), str(root), "--hosted-gui"], cwd=root,
                                 stdin=subprocess.DEVNULL, capture_output=True, timeout=24)
        except subprocess.TimeoutExpired:
            print("D7_NATIVE_DIALOGS_FAIL: native fixture timed out", file=sys.stderr)
            return 1
        except OSError:
            print("D7_NATIVE_DIALOGS_FAIL: native fixture could not start", file=sys.stderr)
            return 1
        receipt = root / "result.txt"
        try:
            with receipt.open("rb") as file:
                result = file.read(256).decode("ascii").strip()
        except (OSError, UnicodeError):
            result = ""
        if run.returncode != 0 or result != "D7_NATIVE_DIALOGS_PASS":
            # The child emits fixed phrases only. Never forward arbitrary process logs or data.
            match = re.fullmatch(r"D7_NATIVE_DIALOGS_FAIL step=(\d{1,3}) ([ -~]{1,180})",result)
            detail = f" in fixture phase {match[1]}" if match else ""
            if match and match[2] in {
                "hosted-mac-window-not-active",
                "invalid-preview-allowed-apply",
                "invalid-preview-allowed-save",
                "invalid-preview-mutated-draft",
                "out-of-range-number-not-selected",
                "out-of-range-editor-not-focused",
            }:
                detail += f" [{match[2]}]"
            print(f"D7_NATIVE_DIALOGS_FAIL: native sequence failed{detail} (exit={run.returncode})", file=sys.stderr)
            return 1
        if {p.name for p in root.iterdir()} != {
            "approved.json", "old.json", "range.json", "forbidden.json", "result.txt"
        }:
            print("D7_NATIVE_DIALOGS_FAIL: unexpected test output or a screenshot", file=sys.stderr)
            return 1
    print("D7_NATIVE_DIALOGS_PASS: live JUCE controls and file dialogs; no clipboard, audio, or model")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
