#!/usr/bin/env python3
"""Build and exercise the developer-only one-shot helper, never user media."""
import os
from pathlib import Path
import platform
import select
import signal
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
    need(signal.getsignal(signal.SIGCHLD) == signal.SIG_DFL,
         "test runner requires default child wait policy")
    root = Path(__file__).resolve().parents[2]
    source = root / "tests/desktop/mac_mp3_decode_helper.cpp"
    with tempfile.TemporaryDirectory(prefix="vg-mp3-retire.", dir="/private/tmp") as temp:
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

        mono = only_synthetic()["mono-cbr.mp3"]
        ticket = 0x1234567800000001
        good = struct.pack("<IIQII", 0x3251504d, 1, ticket, len(mono), 0) + mono

        def start():
            return subprocess.Popen([os.fspath(binary)], stdin=subprocess.PIPE,
                                    stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                    cwd=work, env={})

        def reaped(child):
            need(child.returncode is not None, "missing termination status")
            try:
                os.waitpid(child.pid, os.WNOHANG)
            except ChildProcessError:
                return
            raise ValueError("owned child was not reaped by Popen")

        def accept(data, status, eof, retired):
            return (eof and retired and status == 0 and len(data) == 32 + 16 * 640
                    and struct.unpack_from("<IIQIIII", data) ==
                    (0x3252504d, 1, ticket, 44100, 1, 24192, 640))

        # One child owner in this single-threaded runner; default SIGCHLD,
        # never signal a bare PID or a process group, and never wait elsewhere
        # before communicate/poll has retired this exact child.
        def finish(child, cancel=False, deadline=5):
            killed = False
            if cancel:
                child.kill()
                killed = True
            try:
                out, err = child.communicate(timeout=deadline)
            except subprocess.TimeoutExpired:
                child.kill()
                killed = True
                out, err = child.communicate(timeout=5)
            need(not err, "unexpected helper diagnostics")
            reaped(child)
            return out, not killed, child.returncode

        with start() as child:
            child.stdin.write(good)
            child.stdin.flush()
            readable, _, _ = select.select([child.stdout], [], [], 0.1)
            need(not readable and child.poll() is None, "helper replied before EOF")
            child.stdin.close()
            child.stdin = None
            out, eligible, status = finish(child)
            need(eligible and accept(out, status, True, True), "verified reply not accepted")
            need(not accept(out, status, False, True)
                 and not accept(out, status, True, False)
                 and not accept(out[:-1], status, True, True)
                 and not accept(out, -signal.SIGABRT, True, True),
                 "acceptance fence allowed EOF/exit/partial/crash")
        for mode in ("timeout", "cancel", "signal", "truncated"):
            with start() as child:
                opts = {}
                if mode == "signal":
                    child.send_signal(signal.SIGABRT)
                elif mode == "cancel":
                    opts["cancel"] = True
                elif mode == "timeout":
                    # Keep a partial input open: no EOF, hence no decode.
                    child.stdin.write(good[:8])
                    child.stdin.flush()
                    # communicate() would close stdin itself, so hold another
                    # writer until after the child was killed and reaped.
                    with os.fdopen(os.dup(child.stdin.fileno()), "wb"):
                        data, eligible, status = finish(child, deadline=0.1)
                    need(not data and not eligible and status == -signal.SIGKILL,
                         "timeout child was not killed and reaped")
                    continue
                else:
                    child.stdin.write(good[:-1])
                    child.stdin.close()
                    child.stdin = None
                data, eligible, status = finish(child, **opts)
                expected = (-signal.SIGABRT if mode == "signal" else
                            -signal.SIGKILL if mode == "cancel" else None)
                need(not data and (status > 0 if expected is None else status == expected)
                     and not accept(data, status, True, True), mode)
        print("PASS exact helper: EOF and retired exit required; cancel, timeout, signal and truncated request not published")


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, subprocess.TimeoutExpired) as error:
        print(f"FAIL {error}", file=sys.stderr)
        sys.exit(1)
