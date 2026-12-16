"""Exercise the actual native app's project menu handlers behind test args.
Run in an interactive Windows/macOS session or authenticated Xvfb. The fixture is copied into a new
test directory so intentional revision changes never touch an original WAV.
"""
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import time

app, audio, root = map(lambda x: Path(x).resolve(), sys.argv[1:])
if sys.platform.startswith("linux"):
    assert re.fullmatch(r"127\.0\.0\.1:[1-9][0-9]{0,3}", os.environ.get("DISPLAY", ""))
    assert Path(os.environ["XAUTHORITY"]).is_file(), "requires authenticated isolated Xvfb"
root.mkdir()
sources = root / "audio"
sources.mkdir()
source = sources / "干声 take.wav"
shutil.copy2(audio, source)
source_hash = hashlib.sha256(source.read_bytes()).digest()
project = root / "demo.vgproject"

def run(args, filename, expected, screenshot=False):
    with (root / (filename + ".log")).open("w") as log:
        p = subprocess.Popen([app, *args], stdout=log, stderr=log)
        try:
            deadline = time.monotonic() + 15
            while time.monotonic() < deadline:
                exited = p.poll() is not None
                body = Path(log.name).read_text(encoding="utf-8", errors="replace")
                # The child writes a status record in multiple writes. Do not
                # treat a concurrently visible, unterminated prefix as a result.
                completed = body[:body.rfind("\n") + 1]
                if expected in completed.splitlines():
                    if screenshot and sys.platform.startswith("linux"):
                        tree = subprocess.check_output(["xwininfo", "-root", "-tree"], text=True)
                        wid = re.search(r'^\s*(0x[0-9a-f]+) "VoxGleam":', tree, re.M)[1]
                        time.sleep(.25)
                        subprocess.check_call(["import", "-window", wid, str(root / (filename + ".png"))])
                    return
                if re.search(r"^PROJECT_(?:SAVE_REFUSED|OPEN_REFUSED|SAVED|OPENED)\b", completed, re.M):
                    raise AssertionError(f"unexpected project result for {filename}: {completed.strip()}")
                if exited:
                    break
                time.sleep(.08)
            raise AssertionError(f"expected {expected} for {filename} but got {Path(log.name).read_text(encoding="utf-8", errors="replace")} exit={p.poll()}")
        finally:
            p.terminate()
            try:
                p.wait(timeout=4)
            except subprocess.TimeoutExpired:
                p.kill()
                p.wait()

run(["--project-save-smoke", source, project], "save", "PROJECT_SAVED")
original_bytes = project.read_bytes()
original = original_bytes.decode("utf-8")
d = json.loads(original)
assert d["dry"] == "audio/干声 take.wav" and not d["room"]
assert d["schemaVersion"] == 1 and d["goal"] == "clarity" and d["channel"] == -1
assert d["startFrame"] == 72_000 and d["frameCount"] == 432_000
run(["--project-open-smoke", project], "reopen", "PROJECT_OPENED 72000 504000 2 device=0 preview=0", True)

# A canonical historical choice is only context; no playback or export state.
project_history = root / "history.vgproject"
text = re.sub(r'("priorChoice"\s*:\s*)""', r'\1"natural"', original)
assert json.loads(text)["priorChoice"] == "natural"
# Keep the exact line endings written by the application. Windows text mode
# would translate LF to CRLF and fail the canonical project check for the wrong reason.
project_history.write_bytes(text.encode("utf-8"))
run(["--project-open-smoke", project_history], "history", "PROJECT_OPENED 72000 504000 2 device=0 preview=0", True)

run(["--project-save-smoke", source, project], "no-overwrite", "PROJECT_SAVE_REFUSED")
assert project.read_bytes() == original_bytes
run(["--project-save-smoke", source, sources / "wrong-root.vgproject"], "inside-default", "PROJECT_SAVED")
outside = root / "elsewhere"
outside.mkdir()
run(["--project-save-smoke", source, outside / "no.vgproject"], "refuse-external-source", "PROJECT_SAVE_REFUSED")
assert not (outside / "no.vgproject").exists()

invalid = {
    "traversal": original.replace("audio/干声 take.wav", "../audio/干声 take.wav"),
    "absolute": original.replace("audio/干声 take.wav", "/tmp/absolute.wav"),
    "broken": original.replace("audio/干声 take.wav", "audio/gone.wav"),
    "device": original.replace("audio/干声 take.wav", "audio/NUL.wav"),
    "duplicate": original.replace("{", '{"schemaVersion":1, ', 1),
    "unknown": original.replace("{", '{"routeDevice":"default", ', 1),
    "wrong-version": re.sub(r'("schemaVersion"\s*:\s*)1', r'\g<1>2', original, count=1),
    "oversize": original + (" " * 16_384),
    "bad-range": re.sub(r'("frameCount"\s*:\s*)432000', r'\g<1>2000000', original, count=1),
    "linked": original.replace("audio/干声 take.wav", "audio/linked.wav"),
}
try:
    (sources / "linked.wav").symlink_to(source.name)
except OSError as err:
    if os.name != "nt" or getattr(err, "winerror", None) != 1314:
        raise
    invalid.pop("linked")
    print("SKIP symlink: Windows runner lacks SeCreateSymbolicLinkPrivilege")
for label, content in invalid.items():
    path = root / (label + ".vgproject")
    assert content != original
    path.write_bytes(content.encode("utf-8"))
    run(["--project-open-smoke", path], label, "PROJECT_OPEN_REFUSED")

st = source.stat()
os.utime(source, ns=(st.st_atime_ns, st.st_mtime_ns + 40_000_000_000))
run(["--project-open-smoke", project], "changed-revision", "PROJECT_OPEN_REFUSED")
assert hashlib.sha256(source.read_bytes()).digest() == source_hash
assert not next(root.glob(".voxgleam-pending-*"), None)
assert not next(root.glob("VoxGleam-Export-*"), None)
print(f"PASS: native project save/reopen, previous vote is read-only, precise 9s range, no device/autoplay, no overwrite, {len(invalid)+1} rejection cases; original audio unmodified")
