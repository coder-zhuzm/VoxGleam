#!/usr/bin/env python3
"""Native developer-only composition test. No caller-supplied paths, media, or binaries."""
import os
from pathlib import Path
import platform
import signal
import subprocess
import sys
import tempfile

from vg_apple_mp3_preview_runner import (
    bounded_run, check_payload, only_synthetic, require_private_directory, stage,
)


def run_fixture(binary, work):
    # A session exclusively owned by this fixture. Timeout is independent of
    # the transaction deadline and also terminates a helper stuck in the codec.
    with subprocess.Popen([os.fspath(binary)], cwd=work, env={}, stdin=subprocess.DEVNULL,
                          start_new_session=True, close_fds=True) as proc:
        try:
            code = proc.wait(timeout=35)
        except subprocess.TimeoutExpired:
            # wait(timeout) has not reaped the leader here. Don't signal after reap.
            try:
                os.killpg(proc.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
            proc.wait()
            raise RuntimeError("native composition exceeded 35 seconds") from None
        if code:
            raise RuntimeError(f"native composition exited {code}")


def main():
    if (len(sys.argv) != 1 or sys.platform != "darwin" or platform.machine() != "arm64"
            or platform.mac_ver()[0].split(".")[0] != "27"):
        raise ValueError("requires macOS 27 arm64 on an isolated test runner, no arguments")
    root = Path(__file__).resolve().parents[2]
    corpus = only_synthetic()
    with tempfile.TemporaryDirectory(prefix="vg-fixed-mp3-", dir="/private/tmp") as tmp:
        work = Path(tmp)
        require_private_directory(work)
        fixed = {key: corpus[key] for key in ("mono-cbr.mp3", "stereo-vbr.mp3")}
        stage(work, fixed)
        env = {key: value for key, value in os.environ.items()
               if not key.startswith(("DYLD_", "LD_")) and key != "SDKROOT"}
        env["TMPDIR"] = str(work)
        compiler = ["/usr/bin/xcrun", "--sdk", "macosx", "clang++", "-arch", "arm64",
                    "-std=c++20", "-O2", "-Wall", "-Wextra", "-Wpedantic", "-Werror",
                    "-DVOXGLEAM_ENABLE_APPLE_AAC_PREVIEW=1",
                    "-DVOXGLEAM_ENABLE_APPLE_MP3_WAVEFORM_CANDIDATE=1",
                    "-I", str(root), "-I", str(root / "core/dsp/include")]
        for name, output, opts in (
            ("mac_mp3_decode_helper.cpp", "vg-mp3-decode-once", []),
            ("mac_mp3_exact_helper_composition_test.cpp", "vg-mp3-parent-test",
             [f'-DVG_TEST_PRIVATE_DIR="{work}"']),
        ):
            bounded_run([*compiler, *opts, str(root / "tests/desktop" / name),
                         "-framework", "AudioToolbox", "-o", str(work / output)],
                        120, f"build {output}", work, env)
        run_fixture(work / "vg-mp3-parent-test", work)
        for name in fixed:
            check_payload(name, (work / name).read_bytes())
        print("PASS native composition completed; both pinned source byte seals unchanged")


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError, ValueError, subprocess.SubprocessError) as error:
        sys.exit(f"FAIL {error}")
