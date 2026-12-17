#!/usr/bin/env python3
"""Opt-in native composition proof, fixed synthetic fixture inputs only."""

import os
from pathlib import Path
import platform
import signal
import sys
import tempfile

from vg_apple_mp3_preview_runner import bounded_run, only_synthetic, require_private_directory, stage


def main():
    if len(sys.argv) != 1 or sys.platform != "darwin" or platform.machine() not in ("arm64", "aarch64"):
        raise ValueError("expected macOS 27 arm64 and no input arguments")
    if platform.mac_ver()[0].split(".")[0] != "27":
        raise ValueError("wrong macOS release")
    if signal.getsignal(signal.SIGCHLD) != signal.SIG_DFL:
        raise ValueError("outside a waitable standalone test process; will not change signal policy")
    source = Path(__file__).resolve().parents[2]
    fixture = source / "tests/desktop/vg_mac_mp3_worker_lifecycle_proof.cpp"
    with tempfile.TemporaryDirectory(prefix="vg-mac-worker-proof.", dir="/private/tmp") as temp:
        work = Path(temp)
        require_private_directory(work)
        inputs = work / "input"
        inputs.mkdir(mode=0o700)
        contents = only_synthetic()
        stage(inputs, {name: contents[name] for name in ("mono-cbr.mp3", "stereo-vbr.mp3", "wrong-magic.mp3")})
        binary = work / "vg_mac_mp3_worker_lifecycle_proof"
        env = {key: value for key, value in os.environ.items()
               if not key.startswith(("DYLD_", "LD_")) and key != "SDKROOT"}
        env["TMPDIR"] = os.fspath(work)
        bounded_run(
            ["/usr/bin/xcrun", "--sdk", "macosx", "clang++", "-arch", "arm64",
             "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror", "-pthread",
             "-DVG_MAC_MP3_PROCESS_COMPOSITION=1", "-DVOXGLEAM_ENABLE_APPLE_AAC_PREVIEW=1",
             "-DVOXGLEAM_ENABLE_APPLE_MP3_WAVEFORM_CANDIDATE=1", "-I", os.fspath(source),
             "-I", os.fspath(source / "core/dsp/include"), os.fspath(fixture),
             "-framework", "AudioToolbox", "-o", os.fspath(binary)],
            75, "compose build", work, env)
        binary.chmod(0o700)
        bounded_run([os.fspath(binary)], 45, "compose proof", work, env)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError) as failure:
        print(f"FAIL {failure}", file=sys.stderr)
        sys.exit(1)
