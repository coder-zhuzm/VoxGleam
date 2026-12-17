#!/usr/bin/env python3
"""Verify the decode-only adapter with the pinned synthetic corpus."""
import os
from pathlib import Path
import platform
import sys
import tempfile

from vg_apple_mp3_preview_runner import bounded_run, only_synthetic, require_private_directory, stage


def main():
    if (len(sys.argv) != 1 or sys.platform != "darwin" or platform.machine() != "arm64"
            or platform.mac_ver()[0].split(".")[0] != "27"):
        raise ValueError("expected macOS 27 arm64 and no input arguments")
    root = Path(__file__).resolve().parents[2]
    fixture = root / "tests/desktop/vg_mac_mp3_worker_decode_test.cpp"
    with tempfile.TemporaryDirectory(prefix="vg-mp3-packet.", dir="/private/tmp") as temp:
        work = Path(temp)
        require_private_directory(work)
        inputs = work / "input"
        inputs.mkdir(mode=0o700)
        corpus = only_synthetic()
        stage(inputs, {name: corpus[name] for name in ("mono-cbr.mp3", "stereo-vbr.mp3", "wrong-magic.mp3")})
        binary = work / "vg-mp3-worker-decode-test"
        env = {key: value for key, value in os.environ.items()
               if not key.startswith(("DYLD_", "LD_")) and key != "SDKROOT"}
        bounded_run(["/usr/bin/xcrun", "--sdk", "macosx", "clang++", "-arch", "arm64",
                     "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror", "-pthread",
                     "-DVOXGLEAM_ENABLE_APPLE_AAC_PREVIEW=1", "-DVOXGLEAM_ENABLE_APPLE_MP3_WAVEFORM_CANDIDATE=1",
                     "-I", os.fspath(root), "-I", os.fspath(root / "core/dsp/include"),
                     os.fspath(fixture), "-framework", "AudioToolbox", "-o", os.fspath(binary)],
                    75, "worker adapter build", work, env)
        bounded_run([os.fspath(binary)], 30, "worker adapter", work, env)
        parent_fixture = root / "tests/desktop/mac_mp3_parent_snapshot_test.cpp"
        parent_binary = work / "vg-mp3-parent-snapshot"
        bounded_run(["/usr/bin/xcrun", "--sdk", "macosx", "clang++", "-arch", "arm64",
                     "-std=c++20", "-O2", "-Wall", "-Wextra", "-Wpedantic", "-Werror", "-pthread",
                     "-DVOXGLEAM_ENABLE_APPLE_AAC_PREVIEW=1", "-DVOXGLEAM_ENABLE_APPLE_MP3_WAVEFORM_CANDIDATE=1",
                     "-I", os.fspath(root), "-I", os.fspath(root / "core/dsp/include"),
                     os.fspath(parent_fixture), "-framework", "AudioToolbox", "-o", os.fspath(parent_binary)],
                    75, "parent snapshot build", work, env)
        bounded_run([os.fspath(parent_binary), os.fspath(inputs)], 30, "parent snapshot and real decoder", work, env)


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError) as error:
        print(f"FAIL {error}", file=sys.stderr)
        sys.exit(1)
