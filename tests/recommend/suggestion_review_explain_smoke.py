"""Synthetic smoke for optional CLI explanation; no model/project/device I/O."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

EXE = Path(sys.argv[1]).resolve(strict=True)
NEUTRAL = ("--review-saved-stdin", "--baseline", "neutral-v1")
PAIRED = ("--review-paired-stdin", "--baseline", "saved-tone-v1")
EXPLAIN = ("--format", "explain-v1")
PROCESSING = ("--format", "explain-v2")
PRIVATE = "private-synthetic-comment"
FENCE = b"\x60" * 3
TONE = {"hpfHz": 75, "eq[0].hz": 1000, "eq[0].q": 1, "eq[0].db": -1.25,
        "eq[1].hz": 0, "eq[1].q": 1, "eq[1].db": 0, "comp.thresholdDbfs": -20,
        "comp.ratio": 1.5, "comp.attackMs": 5, "comp.releaseMs": 100,
        "deEss.hz": 6500, "deEss.maxReductionDb": 0}


def v1(**known):
    return json.dumps({"schemaVersion": 1, "params": known}).encode()


def test(folder: Path):
    cases = 0

    def run(payload, args, expected, *, offset=0):
        nonlocal cases
        cases += 1
        path = folder / f"{PRIVATE}-{cases}.txt"
        path.write_bytes(payload)
        entries = set(folder.iterdir())
        with path.open("rb") as input_file:
            input_file.seek(offset)
            result = subprocess.run([EXE, *args], stdin=input_file, cwd=folder,
                                    capture_output=True, timeout=8)
        assert result.returncode == expected, (cases, result.returncode, result.stderr)
        assert PRIVATE.encode() not in result.stdout + result.stderr
        assert path.read_bytes() == payload and set(folder.iterdir()) == entries
        return result

    def review(payload, expected, status, mode=NEUTRAL):
        result = run(payload, (*mode, *EXPLAIN), expected)
        assert not result.stderr and len(result.stdout.splitlines()) == 1
        report = json.loads(result.stdout)
        assert set(report) == {"schemaVersion", "kind", "baseline", "projectBound", "applied",
                               "applicable", "status", "validation", "changes", "nextStep"}
        assert report["schemaVersion"] == 1 and report["kind"] == "offline-suggestion-explanation"
        assert report["baseline"] == mode[2] and report["status"] == status
        assert all(report[key] is False for key in ("projectBound", "applied", "applicable"))
        if status == "preview":
            assert report["validation"] == {"code": "ok", "input": "proposal"}
            assert report["changes"] and report["nextStep"]["action"] == "review_original_in_workbench"
            assert "current offline draft" in report["nextStep"]["question"]
        else:
            assert not report["changes"]
            assert report["nextStep"] == {"action": "nothing_to_apply" if status == "unchanged"
                                          else "correct_input_and_preview_again"}
        return report, result.stdout

    change = v1(hpfHz=80, **{"comp.ratio": 1})
    preview, no_apply_report = review(change, 0, "preview")
    assert preview["changes"] == [{"parameter": "hpfHz", "before": None, "after": 80}]
    assert review(change, 0, "preview")[1] == no_apply_report
    old = json.loads(run(change, NEUTRAL, 0).stdout)
    assert old["kind"] == "offline-suggestion-dry-run" and old["changes"] == preview["changes"]
    assert "nextStep" not in old
    unchanged, _ = review(v1(hpfHz=None, **{"comp.ratio": 1}), 0, "unchanged")
    assert unchanged["validation"] == {"code": "no_change", "input": "proposal",
                                       "hint": "proposal_matches_selected_baseline"}

    base = v1(**TONE)
    paired, _ = review(base + b"\r\n" + v1(hpfHz=95), 0, "preview", PAIRED)
    assert paired["changes"] == [{"parameter": "hpfHz", "before": 75, "after": 95}]
    review(base + b"\n" + v1(hpfHz=75), 0, "unchanged", PAIRED)
    for payload, code, origin in ((base, "missing_proposal", "proposal"),
                                  (change + change, "invalid_saved_tone_baseline", "baseline")):
        report, _ = review(payload, 4, "rejected", PAIRED)
        assert (report["validation"]["code"], report["validation"]["input"]) == (code, origin)

    raw = b'\r\n{"schemaVersion":1,\r"params":{"hpfHz":23333}}'
    report, transcript = review(raw, 4, "rejected")
    assert b"23333" not in transcript
    assert report["validation"] == {
        "code": "out_of_range", "input": "proposal", "hint": "use_allowed_parameter_range",
        "line": 3, "parameter": "hpfHz", "range": {"min": 45, "max": 110}, "allowsNull": True
    }
    raw = FENCE+b'json\r\n{"schemaVersion":1,"params":{\r\n"comp.ratio":3e-19}}\r\n'+FENCE
    r, transcript = review(raw, 4, "rejected")
    assert b"3e-19" not in transcript
    assert r["validation"] == {
        "code": "invalid_syntax", "input": "proposal", "hint": "use_fixed_decimal",
        "line": 3, "parameter": "comp.ratio", "maxDecimalPlaces": 6, "allowsNull": False
    }
    r, transcript = review(base + b'\n{"schemaVersion":1,"params":{\n"eq[1].db":1.25}}', 4, "rejected", PAIRED)
    assert b"1.25" not in transcript
    assert r["validation"] == {
        "code": "out_of_range", "input": "proposal", "hint": "set_eq_frequency_or_zero_gain",
        "line": 2, "parameter": "eq[1].db", "frequencyRangeHz": {"min": 40, "max": 16000}
    }

    for payload, code, hint, line in (
        (b'{\n"params":{"comp.ratio":2},"schemaVersion":1,"schemaVersion":1}',
         "duplicate_field", "remove_duplicate_keys", 2),
        (f'{{"schemaVersion":1,\n"params":{{"{PRIVATE}":"ignored"}}}}'.encode(),
         "forbidden_field", "remove_fields_not_in_v1", 2),
        (b'{"schemaVersion":2,"params":{"hpfHz":80}}', "unsupported_schema", "use_schema_version_1", None),
        (b'{broken syntax', "invalid_syntax", "use_one_v1_suggestion_object", None),
        (change + change, "invalid_syntax", "use_one_v1_suggestion_object", None),
        (change + b'\0', "invalid_syntax", "use_one_v1_suggestion_object", None),
        (no_apply_report, "forbidden_field", "remove_fields_not_in_v1", 1),
    ):
        r, _ = review(payload, 4, "rejected")
        expected = {"code": code, "hint": hint, "input": "proposal"}
        if line:
            expected["line"] = line
        assert r["validation"] == expected, (r, expected)

    review(change.ljust(4096, b" "), 0, "preview")
    oversized, _ = review(base + change.ljust(4097, b" "), 4, "rejected", PAIRED)
    assert oversized["validation"]["code"] == "too_large"
    review(base.rjust(4096, b" ") + change.ljust(4096, b" "), 0, "preview", PAIRED)
    for data, args, status, pos in (
        (change.ljust(4097, b" "), (*NEUTRAL, *EXPLAIN), 3, 0),
        (base.rjust(4096, b" ") + change.ljust(4097, b" "), (*PAIRED, *EXPLAIN), 3, 0),
        (change, (*NEUTRAL, *EXPLAIN), 3, 1),
        (change, (*NEUTRAL, "--format", PRIVATE), 2, 0),
        (change, (*NEUTRAL, *EXPLAIN, "--apply"), 2, 0),
        (change, (*NEUTRAL, *EXPLAIN, PRIVATE), 2, 0),
        (b"{}", NEUTRAL, 4, 0),
    ):
        r = run(data, args, status, offset=pos)
        assert not r.stdout and r.stderr

    def processing(payload, effect, mode=NEUTRAL, expected=0):
        legacy, _ = review(payload, expected,
                           "rejected" if expected else "unchanged" if effect == "unchanged" else "preview", mode)
        raw = run(payload, (*mode, *PROCESSING), expected)
        assert not raw.stderr and len(raw.stdout.splitlines()) == 1
        report = json.loads(raw.stdout)
        assert report.pop("processing") == {"comparison": effect, "audibilityTested": False}
        assert report["schemaVersion"] == 2
        if effect == "settings_only":
            followup = report.pop("nextStep")
            assert followup["action"] == "keep_as_draft_if_intended" and "question" not in followup
            assert "selected baseline" in followup["message"]
            legacy.pop("nextStep")
        assert {**report, "schemaVersion": 1} == legacy
        return raw.stdout

    # Neutral controls may be edited yet have no effect until enabled. In
    # paired mode the same control can actually change effective processing.
    inactive = v1(**{"eq[1].hz": 5500, "eq[1].q": 0.6, "comp.attackMs": 36, "deEss.hz": 9300})
    settings_report = processing(inactive, "settings_only")
    processing(base + b"\n" + inactive, "effective_settings_changed", PAIRED)
    processing(base + b"\n" + v1(**{"eq[1].hz": 5500, "deEss.hz": 9300}), "settings_only", PAIRED)
    processing(v1(**{"comp.ratio": 2}), "effective_settings_changed")
    processing(v1(**{"eq[1].hz": 5500, "eq[1].db": 2}), "effective_settings_changed")
    processing(v1(**{"deEss.maxReductionDb": 2}), "effective_settings_changed")
    processing(v1(hpfHz=None), "unchanged")
    processing(base + b"\n" + v1(**{"comp.ratio": 33}), "not_evaluated", PAIRED, 4)
    processing(settings_report, "not_evaluated", expected=4)
    run(change, (*NEUTRAL, *PROCESSING, "--apply"), 2)

    # Paired v2 pinpoints a *baseline* problem without echoing values, leaking
    # unknown keys, or changing the historical default / explain-v1 payload.
    missing = {k: v for k, v in TONE.items() if k != "comp.attackMs"}
    for baseline_bytes, details, forbidden in (
        (v1(**missing), {"reason": "incomplete_saved_tone", "hint": "include_missing_tone_parameter",
                         "parameter": "comp.attackMs"}, None),
        (v1(**{**TONE, "comp.ratio": 97}).replace(b'"comp.ratio"', b'\r\n"comp.ratio"'),
         {"reason": "out_of_range", "hint": "use_allowed_parameter_range", "parameter": "comp.ratio",
          "line": 2, "range": {"min": 1, "max": 3}}, b"97"),
        (v1(**{**TONE, "comp.ratio": 2}).replace(b'"comp.ratio": 2', b'"comp.ratio": 2e-19'),
         {"reason": "invalid_syntax", "hint": "use_fixed_decimal", "parameter": "comp.ratio",
          "line": 1, "maxDecimalPlaces": 6, "allowsNull": False}, b"2e-19"),
        (v1(**{**TONE, PRIVATE: 1}),
         {"reason": "forbidden_field", "hint": "remove_fields_not_in_v1", "line": 1}, PRIVATE.encode()),
    ):
        payload = baseline_bytes + b"\r\n" + change
        result = run(payload, (*PAIRED, *PROCESSING), 4)
        report = json.loads(result.stdout)
        assert not result.stderr and (not forbidden or forbidden not in result.stdout)
        assert report["validation"] == {"code": "invalid_saved_tone_baseline", "input": "baseline", **details}
        assert report["status"] == "rejected" and report["changes"] == []
        assert report["processing"] == {"comparison": "not_evaluated", "audibilityTested": False}
        assert all(report[k] is False for k in ("projectBound", "applied", "applicable"))
        old, _ = review(payload, 4, "rejected", PAIRED)
        assert old["validation"] == {"code": "invalid_saved_tone_baseline", "input": "baseline",
                                     "hint": "use_complete_13_parameter_snapshot"}
        old_default = run(payload, PAIRED, 4)
        assert old_default.stderr.strip() == b"Review refused: invalid_saved_tone_baseline."
        assert not old_default.stdout
    # An unframed first document cannot safely locate a validation error.
    refused = run(b"not a baseline\n" + change, (*PAIRED, *PROCESSING), 4)
    assert json.loads(refused.stdout)["validation"] == {
        "code": "invalid_saved_tone_baseline", "input": "baseline", "hint": "use_complete_13_parameter_snapshot"}

    rejected_pipe = subprocess.run([EXE, *NEUTRAL, *EXPLAIN], input=change, cwd=folder,
                                   capture_output=True, timeout=8)
    assert rejected_pipe.returncode == 3 and not rejected_pipe.stdout
    print(f"PASS {cases+1} explanation cases: deterministic preview, no change, safe rejection, no Apply")


with tempfile.TemporaryDirectory(prefix="voxgleam-explain-synthetic-") as output:
    test(Path(output))
