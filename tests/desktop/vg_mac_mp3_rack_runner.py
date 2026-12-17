#!/usr/bin/env python3
"""Stage the native RackPanel fixture and fixed synthetic corpus, never user media."""
import os
from pathlib import Path
import platform
import shutil
import signal
import sys
import tempfile

from vg_apple_mp3_preview_runner import bounded_run, only_synthetic, require_private_directory, stage


def main():
    if (len(sys.argv) != 2 or sys.platform != "darwin" or platform.machine() != "arm64"
            or platform.mac_ver()[0].split(".")[0] != "27"):
        raise ValueError("expected macOS 27 arm64 and the built fixture executable")
    if signal.getsignal(signal.SIGCHLD) != signal.SIG_DFL:
        raise ValueError("expected default child-wait policy")
    fixture = Path(sys.argv[1]).resolve(strict=True)
    if fixture.name != "vg_mp3_rack_panel_fixture" or not fixture.is_file():
        raise ValueError("expected the native RackPanel fixture target, not arbitrary media")
    with tempfile.TemporaryDirectory(prefix="vg-mac-worker-proof.", dir="/private/tmp") as temp:
        work = Path(temp)
        require_private_directory(work)
        inputs = work / "input"
        inputs.mkdir(mode=0o700)
        contents = only_synthetic()
        stage(inputs, {name: contents[name] for name in ("mono-cbr.mp3", "stereo-vbr.mp3", "wrong-magic.mp3")})
        binary = work / "vg_mac_mp3_worker_lifecycle_proof"
        shutil.copyfile(fixture, binary)
        binary.chmod(0o700)
        env = {key: value for key, value in os.environ.items()
               if not key.startswith(("DYLD_", "LD_")) and key != "SDKROOT"}
        env["TMPDIR"] = os.fspath(work)
        bounded_run([os.fspath(binary)], 60, "native rack proof", work, env)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError) as failure:
        print(f"FAIL {failure}", file=sys.stderr)
        sys.exit(1)
