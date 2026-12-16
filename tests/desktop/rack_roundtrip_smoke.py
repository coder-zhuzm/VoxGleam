"""Smoke-only: trigger the JUCE verbs in a live native window, not system mouse input."""
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time

app, wave = (Path(x).resolve(strict=True) for x in sys.argv[1:])

for flag, state in (("--rack-roundtrip-smoke", "0"), ("--rack-occupied-roundtrip-smoke", "4")):
    with tempfile.TemporaryFile(mode="w+b") as log:
        process = subprocess.Popen([app, flag, wave], stdout=log, stderr=log)
        try:
            until = time.monotonic() + 20
            while time.monotonic() < until:
                log.seek(0)
                evidence = log.read().decode("utf-8", "replace")
                a = re.search(r"RACK_TAB rack output=0 state=(\d+) armed=0 source=1 start=(\d+) end=(\d+)", evidence)
                b = re.search(r"RACK_TAB analysis output=0 state=0 armed=0 source=1 start=(\d+) end=(\d+)", evidence)
                if a and b:
                    assert a.group(1) == state and a.groups()[1:] == b.groups() == ("0", "576000"), evidence
                    assert a.start() < b.start(), evidence
                    break
                if process.poll() is not None:
                    raise AssertionError(f"{flag}: app exited unexpectedly ({process.returncode}): {evidence}")
                time.sleep(.08)
            else:
                raise AssertionError(f"{flag}: no rack round trip: {evidence}")
        finally:
            if process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()
print("PASS native Rack callback smoke: source and 576000-frame selection preserved; output disarmed in disconnected and synthetic occupied states")
