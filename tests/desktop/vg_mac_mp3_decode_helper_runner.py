#!/usr/bin/env python3
"""Build and exercise the developer-only one-shot helper, never user media."""
import os
from pathlib import Path
import platform
import struct
import subprocess
import sys
import tempfile

from vg_apple_mp3_preview_runner import bounded_run, only_synthetic, require_private_directory


def need(condition, what):
    if not condition:
        raise ValueError(what)


def main():
    need(len(sys.argv) == 1 and sys.platform == "darwin" and platform.machine() == "arm64"
         and platform.mac_ver()[0].split(".")[0] == "27", "expected macOS 27 arm64, no arguments")
    root = Path(__file__).resolve().parents[2]
    source = root / "tests/desktop/mac_mp3_decode_helper.cpp"
    with tempfile.TemporaryDirectory(prefix="vg-mp3-helper.", dir="/private/tmp") as temp:
        work = Path(temp)
        require_private_directory(work)
        binary = work / "vg-mp3-decode-once"
        env = {k:v for k,v in os.environ.items()
               if not k.startswith(("DYLD_", "LD_")) and k != "SDKROOT"}
        bounded_run(["/usr/bin/xcrun", "--sdk", "macosx", "clang++", "-arch", "arm64",
                     "-std=c++20", "-O2", "-Wall", "-Wextra", "-Wpedantic", "-Werror",
                     "-DVOXGLEAM_ENABLE_APPLE_AAC_PREVIEW=1", "-DVOXGLEAM_ENABLE_APPLE_MP3_WAVEFORM_CANDIDATE=1",
                     "-I", os.fspath(root), "-I", os.fspath(root / "core/dsp/include"),
                     os.fspath(source), "-framework", "AudioToolbox", "-o", os.fspath(binary)],
                    75, "one-shot helper build", work, env)

        def call(body, args=()):
            return subprocess.run([os.fspath(binary), *args], input=body, capture_output=True,
                                  cwd=work, env={}, timeout=10, check=False)

        def req(n, flags=0):
            return struct.pack("<IIQII", 0x3251504d, 1, 0x1234567800000001, n, flags)

        corpus = only_synthetic()
        mono = corpus["mono-cbr.mp3"]
        stereo = corpus["stereo-vbr.mp3"]
        good = req(len(mono)) + mono
        for media, rate, channels, frames in ((mono, 44100, 1, 24192), (stereo, 48000, 2, 25344)):
            result = call(req(len(media)) + media)
            need(result.returncode == 0 and not result.stderr, "valid decoder exit")
            need(len(result.stdout) == 32 + 16 * 640, "bounded waveform length")
            tag, version, ticket = struct.unpack_from("<IIQ", result.stdout)
            need((tag, version, ticket) == (0x3252504d, 1, 0x1234567800000001),
                 "reply identity")
            need(struct.unpack_from("<IIII", result.stdout, 16) == (rate, channels, frames, 640),
                 "reply source shape")
        bad = corpus["wrong-magic.mp3"]
        for label, body, args in (
            ("short header", good[:23], ()), ("short body", good[:-1], ()),
            ("trailing byte", good + b"\x00", ()), ("extra request", good + good, ()),
            ("oversized body declaration", req(16 * 1024 * 1024 + 1), ()),
            ("reserved flags", req(len(mono), 1) + mono, ()),
            ("bad codec payload", req(len(bad)) + bad, ()), ("unexpected argument", good, ("ignored",)),
        ):
            result = call(body, args)
            need(result.returncode > 0 and result.stdout == b"" and result.stderr == b"", label)
        print("PASS one-shot helper: native mono/stereo, exact EOF, eight clean refusals")


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, subprocess.TimeoutExpired) as error:
        print(f"FAIL {error}", file=sys.stderr)
        sys.exit(1)
