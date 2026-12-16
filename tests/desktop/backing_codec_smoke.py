"""Check the desktop's backing codec adapter with generated PCM; no audio I/O."""
from hashlib import sha256
from pathlib import Path
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile

app = Path(sys.argv[1]).resolve(strict=True)
expect_flac = "--flac" in sys.argv[2:]


def aiff(path, rate, channels=2):
    frames = 5000  # crosses the decoder's chunk boundary
    exponent = rate.bit_length() - 1
    extended = struct.pack(">HQ", 16383 + exponent, rate << (63 - exponent))

    def chunk(tag, data):
        return tag + struct.pack(">I", len(data)) + data + bytes(len(data) % 2)

    samples = [8192, -16384] + [0] * (channels - 2)
    payload = struct.pack(">HHI", 0, 0, 0) + struct.pack(">" + "h" * channels, *samples) * frames
    body = (b"AIFF" +
            chunk(b"COMM", struct.pack(">HIH", channels, frames, 16) + extended) +
            chunk(b"SSND", payload))
    path.write_bytes(b"FORM" + struct.pack(">I", len(body)) + body)


def invoke(path, ok):
    original = sha256(path.read_bytes()).digest()
    run = subprocess.run([app, "--backing-codec-preview-smoke", path],
                         capture_output=True, text=True, timeout=15, env={**os.environ, "LC_ALL": "C"})
    assert sha256(path.read_bytes()).digest() == original, "fixture was altered"
    if ok:
        match = re.search(r"BACKING_CODEC (44100|48000) 2 5000 (\S+) (\S+)", run.stderr)
        assert run.returncode == 0 and match, run.stderr
        left, right = map(float, match.groups()[1:])
        assert abs(left - .25) < .001 and abs(right + .5) < .001, run.stderr
    else:
        assert run.returncode == 1 and "BACKING_CODEC_REJECTED" in run.stderr, run.stderr


with tempfile.TemporaryDirectory(prefix="vox-codec-") as temp:
    root = Path(temp)
    fixture = root / "伴奏.AIFF"
    aiff(fixture, 48000)
    invoke(fixture, True)
    another = root / "44k.aif"
    aiff(another, 44100)
    invoke(another, True)
    wrong_rate = root / "unsupported.aiff"
    aiff(wrong_rate, 32000)
    invoke(wrong_rate, False)
    wrong_channels = root / "surround.aiff"
    aiff(wrong_channels, 3)
    invoke(wrong_channels, False)
    mislabeled = root / "mislabeled.aiff"
    mislabeled.write_bytes(b"not an audio file" * 32)
    invoke(mislabeled, False)
    if expect_flac:
        ffmpeg = shutil.which("ffmpeg")
        assert ffmpeg, "FLAC fixture mode requires ffmpeg"
        flac = root / "伴奏.flac"
        subprocess.run([ffmpeg, "-nostdin", "-v", "error", "-i", fixture, flac], check=True, timeout=20)
        invoke(flac, True)
print("PASS local backing codec preview: channel peaks, format guards, read-only synthetic files; no device")
