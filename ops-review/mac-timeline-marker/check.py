"""Exercise the debug tool only, in disposable private directories; no audio I/O."""
import hashlib
import math
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import wave

def invoke(binary, cwd, *args, success=True, message=""):
    run = subprocess.run([binary, *args], cwd=cwd, capture_output=True, text=True, timeout=90)
    if (run.returncode == 0) != success or message not in (run.stdout + run.stderr):
        raise RuntimeError(f"{args}: {run.returncode}: {run.stdout} {run.stderr}")

def inspect_marker(folder):
    for name, nch in [("raw.wav", 1), ("wet.wav", 2)]:
        with wave.open(str(folder / name), "rb") as track:
            assert (track.getnchannels(), track.getsampwidth(), track.getframerate(), track.getnframes()) == (nch, 3, 48000, 288000)
            data = track.readframes(288000)
        assert len(data) == 288000*nch*3
        if nch != 2:
            continue
        for second, frequencies in enumerate([(0, 0), (440, 0), (0, 0), (0, 660), (440, 660), (0, 0)]):
            for channel, freq in enumerate(frequencies):
                at = second * 48000 * 6 + channel * 3
                pcm = [int.from_bytes(data[at+i*6:at+i*6+3], "little", signed=True) for i in range(48000)]
                if not freq:
                    assert not any(pcm)
                else:
                    peak = max(map(abs, pcm))
                    assert abs(20 * math.log10(peak / 8388607) + 24) < 0.01
                    assert sum(a <= 0 < b for a, b in zip(pcm, pcm[1:])) == freq
                    assert pcm[0] == pcm[-1] == 0
                    assert all(abs(x) <= peak * i / 480 + 2 for i, x in enumerate(pcm[:480]))
                    assert all(abs(x) <= peak * i / 480 + 2 for i, x in enumerate(reversed(pcm[-480:])))

def main():
    if len(sys.argv) != 2 or not __debug__:
        raise SystemExit("check.py /absolute/path/to/marker (no -O)")
    binary = Path(sys.argv[1]).resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix="vg-marker-") as private, tempfile.TemporaryDirectory(prefix="vg-copy-") as copy:
        d = Path(private)
        copy = Path(copy)
        invoke(binary, d, "--verify-isolated", success=False)
        assert not list(d.iterdir())
        invoke(binary, d, "--create-for-disposable-mac-account", success=False)
        assert not list(d.iterdir())
        invoke(binary, d, "--create-isolated", message="PASS registered")
        root = d / "isolated-marker-project"
        take = root / "Stereo Marker 48k"
        inspect_marker(take)
        def manifest():
            return {p.relative_to(d): (p.stat().st_ino, hashlib.sha256(p.read_bytes()).digest()) for p in d.rglob("*") if p.is_file()}
        before = manifest()
        invoke(binary, d, "--verify-isolated", message="PASS registered")
        invoke(binary, d, "--create-isolated", success=False, message="refusing existing")
        assert manifest() == before
        shutil.copytree(root, copy / root.name)
        invoke(binary, copy, "--verify-isolated", success=False, message="exact pair not in this catalog")
        assert manifest() == before
    print("PASS marker geometry, L/R/silence/fades, fresh creation, cold reopen, silent prepare, duplicate and copy rejection")

if __name__ == "__main__":
    main()
