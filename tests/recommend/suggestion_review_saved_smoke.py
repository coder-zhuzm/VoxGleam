"""Standalone synthetic D7 dry-run tests: pass the already-built CLI path."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

EXE = Path(sys.argv[1]).resolve(strict=True)
MODE = ("--review-paired-stdin", "--baseline", "saved-tone-v1")
NEUTRAL = ("--review-saved-stdin", "--baseline", "neutral-v1")
SECRET = b"private-synthetic-marker"
FENCE = b"\x60" * 3
TONE = {
    "hpfHz": 75, "eq[0].hz": 2200, "eq[0].q": 0.75, "eq[0].db": -1.25,
    "eq[1].hz": 0, "eq[1].q": 1, "eq[1].db": 0,
    "comp.thresholdDbfs": -20, "comp.ratio": 1.5, "comp.attackMs": 5,
    "comp.releaseMs": 100, "deEss.hz": 6500, "deEss.maxReductionDb": 2,
}


def suggestion(fields: dict, **extra) -> bytes:
    return json.dumps({"schemaVersion": 1, "params": fields, **extra}).encode()


def test(folder: Path) -> None:
    cases = 0
    baseline = suggestion(TONE)
    proposal = suggestion({"hpfHz": 97, "eq[0].db": -0.5})

    def run(data: bytes, code: int, args=MODE, offset=0):
        nonlocal cases
        cases += 1
        path = folder / f"{SECRET.decode()}-{cases}.txt"
        path.write_bytes(data)
        names = set(folder.iterdir())
        with path.open("rb") as source:
            source.seek(offset)
            result = subprocess.run([EXE, *args], stdin=source, cwd=folder,
                                    capture_output=True, timeout=8)
        assert result.returncode == code, (cases, result.returncode, result.stderr)
        assert path.read_bytes() == data and names == set(folder.iterdir())
        assert SECRET not in result.stdout + result.stderr
        if code:
            assert not result.stdout and result.stderr
        else:
            assert not result.stderr
        return result.stdout, result.stderr

    report, _ = run(baseline + b"\n" + proposal, 0)
    assert json.loads(report) == {
        "schemaVersion": 1, "kind": "offline-suggestion-dry-run", "baseline": "saved-tone-v1",
        "projectBound": False, "applied": False, "changes": [
            {"parameter": "hpfHz", "before": 75, "after": 97},
            {"parameter": "eq[0].db", "before": -1.25, "after": -0.5},
        ],
    }
    assert run(baseline + b"\r\n" + FENCE + b"json\r\n" + proposal + b"\r\n" + FENCE + b"\r\n", 0)[0] == report
    assert run(baseline + proposal, 0)[0] == report
    assert json.loads(run(baseline + suggestion({"hpfHz": 75}), 0)[0])["changes"] == []
    neutral, _ = run(proposal, 0, NEUTRAL)
    assert json.loads(neutral)["changes"][0] == {"parameter": "hpfHz", "before": None, "after": 97}
    assert json.loads(neutral)["baseline"] == "neutral-v1"
    assert run(baseline + b"\n" + proposal.ljust(4096, b" "), 0)[0] == report
    assert run(baseline.rjust(4096, b" ") + proposal.ljust(4096, b" "), 0)[0] == report
    run(baseline + b"\n" + proposal.ljust(4097, b" "), 4)
    run(baseline.rjust(4097, b" ") + proposal, 4)
    run(baseline.rjust(4096, b" ") + proposal.ljust(4097, b" "), 3)

    for bad in (
        suggestion({"hpfHz": 75}), b"[]", b"\xef\xbb\xbf"+baseline, FENCE+b"json\n"+baseline+b"\n"+FENCE+b"\n",
        suggestion({**TONE, "eq[1].db": 1}), suggestion({**TONE, "comp.ratio": "1.5"}),
        suggestion({**TONE, "outputDb": 0}), suggestion(TONE, project=SECRET.decode()),
        baseline.replace(b'"hpfHz": 75', b'"hpfHz": 75, "hpfHz": 95'),
    ):
        assert b"invalid_saved_tone_baseline" in run(bad + proposal, 4)[1]
    assert b"missing_proposal" in run(baseline + b"\r\n", 4)[1]
    run(baseline + proposal + proposal, 4)
    run(baseline + proposal + b"\0", 4)
    run(baseline + suggestion({"path": SECRET.decode()}), 4)
    run(baseline + suggestion({"eq[1].db": 1}), 4)
    enabled, _ = run(baseline + suggestion({"eq[1].db": 1, "eq[1].hz": 1600}), 0)
    assert json.loads(enabled)["changes"] == [
        {"parameter": "eq[1].hz", "before": 0, "after": 1600},
        {"parameter": "eq[1].db", "before": 0, "after": 1},
    ]
    run(report, 4, NEUTRAL)
    run(baseline + report, 4)
    run(baseline + proposal, 2, MODE + (SECRET.decode(),))
    run(baseline + proposal, 2, ("--review-paired-stdin", "--baseline", "neutral-v1"))
    run(baseline + proposal, 3, offset=1)
    run(b"", 3)
    rejected_pipe = subprocess.run([EXE, *MODE], input=baseline + proposal,
                                   cwd=folder, capture_output=True, timeout=8)
    assert rejected_pipe.returncode == 3 and not rejected_pipe.stdout
    print(f"PASS {cases+1} CLI cases: saved and neutral diffs, byte boundaries, untouched inputs, no app authority")


with tempfile.TemporaryDirectory(prefix="voxgleam-cli-saved-synthetic-") as temp:
    test(Path(temp))
