# D7 · Offline suggestion dry-run CLI candidate

The optional executable reviews one explicitly selected, already saved local suggestion. It does not discover, access or change a Workbench or project. Neutral-v1 is the fixed neutral initial parameter set, **not the user's current project or active preset**. The diff is numerical, not evidence of audibility, quality, or relative differences against the user's rig.

The command requires exactly these local operation arguments:

    voxgleam-suggestion-review --review-saved-stdin --baseline neutral-v1 < approved-local-suggestion.json

In a Windows cmd session use the same syntax with the executable's .exe suffix. PowerShell users should do redirection in cmd or launch the process with their already opened local file bound as standard input; do not pipe the contents in. The example filename is chosen and opened by the person's shell, **not** read as a path by the executable. This executable provides no OS picker, path argument, directory scan or URI. It inspects only the process's inherited stdin descriptor and requires a regular, nonempty complete file of 1–4096 bytes, with stream position at the start. Terminals, pipes, sockets, devices, empty/oversized files, unreadable files and detectable concurrent changes are refused. Files must already be local; the executable does not resolve locations or start network traffic. Normal platform file metadata checks detect usual changes, not adversarial changes preserving identical metadata.

- Missing or extra arguments (including a path, output or server option) are refused **before** the input is inspected/read. --help is static and also never inspects/reads stdin.
- Input must satisfy the existing closed local suggestion grammar (bare object or one isolated JSON code fence, schemaVersion 1, strict finite typed numbers, allowed DSP ranges, no arbitrary strings, paths, commands, transport, output gain, duplicate or unknown fields). Do not use real voice files as negative tests; synthetic small bytes suffice.
- Success emits one JSON line to stdout: schemaVersion 1, kind offline-suggestion-dry-run, baseline neutral-v1, projectBound false, applied false, and changes. Each ordered change has only parameter, before and after. For HPF off before/after is null; other values are numbers. A valid no-op returns an empty changes array. A rejected/malformed input emits no result and a fixed error category only to stderr. No raw input, path, credential, source metadata, source revision or address is emitted. Diagnostic streams can be redirected by the user, never by a CLI option.
- No sound input or output, no file writing, workbench access, service, model subprocess, application/undo or persistent state. The review scope is deliberately synthetic/offline; process arguments are not a substitute for user authorization to apply settings or to let an agent read a different file.
- Exit 0: help/valid report, 2: invalid invocation, 3: wrong input descriptor/size/unstable, 4: rejected suggestion, 5: internal/output failure. Read errors are not presented as successful file validation.

## Handoff and later integration

Do not import the diff report into the Workbench or make it a reusable preset. Its shape is deliberately incompatible with the Workbench's suggestion format. The intended handoff is for the person to view the diff and then paste the **original suggestion** into the Workbench, where Review stages it again against the real current offline draft and shows a fresh review for explicit Apply/Undo. A report never supplies a revision, a capability or any write authorization.

## Verify a saved tone draft on its own

To verify a JSON from the Workbench's **另存参数** (Save parameters) before reusing it as a paired baseline, no second proposal is needed:

    voxgleam-suggestion-review --verify-saved-tone-stdin < saved-tone.json

This operation uses the same inherited, regular-file input rules as neutral review (1–4096 bytes). In Windows cmd, use the .exe suffix. It accepts one bare v1 JSON object with all 13 tone parameter values, including inactive EQ settings; patches, fenced text, context wrappers and reports are not saved tone files. A missing known parameter is named on stderr, with exit 4. Bad input size or descriptor still exits 3. The optional explanation format is only for the review operations, not verification.

On success, the separate `offline-saved-tone-verification` JSON reports `format: saved-tone-v1`, `status: valid`, `parameterCount: 13`, `projectBound: false`, `applied: false`, and `applicable: false`. No tone values, paths or input excerpts are echoed. This checks structure, completeness and ranges only, not authenticity, origin, audibility or which draft is open. Retain the original JSON for a later Workbench review or pair; never use the report in its place.

## Compare against an explicitly selected tone snapshot

For a follow-up proposal, choose an earlier JSON written by **另存参数** in the offline suggestions pane. That action exports all 13 v1 tone values, not audio, output gain, paths, a project, or proof of what is currently open. The CLI accepts one already-opened regular file containing two documents in this order: a complete saved tone JSON, then the new proposal JSON. There is no path argument, second descriptor, fetch, shell execution or app connection in the tool itself.

Create the pair at a **new** local filename. For example, macOS / Linux:

    (set -C; cat approved-local-suggestion.json next-proposal.json > paired-input.txt)
    voxgleam-suggestion-review --review-paired-stdin --baseline saved-tone-v1 < paired-input.txt

Windows cmd: create the new pair with COPY /B, then use the same review command with the .exe suffix:

    copy /b approved-local-suggestion.json+next-proposal.json paired-input.txt
    voxgleam-suggestion-review.exe --review-paired-stdin --baseline saved-tone-v1 < paired-input.txt

Do not use a pipe: the tool rejects non-regular stdin. Use only the two tone JSON files you want to inspect.

The regular pair is limited to 8192 bytes, each document to 4096 bytes. The boundary is the first complete bare JSON object with a single optional LF/CRLF record newline after it. The full baseline requires all 13 recognized keys and the same finite decimals, version and DSP bounds; a partial suggestion, clipboard context, unknown fields, or a third document cannot substitute for it. The original proposal is still checked by Review and may be a narrow v1 patch or its standard fenced form. For example an approved 75 Hz high-pass and a 97 Hz proposal show **75 → 97**, not **off → 97**. A no-op emits an empty changes array.

The report labels this saved-tone-v1 with projectBound:false and applied:false. Any saved or hand-written numerical baseline is unverified and detached from an app revision. The report is not accepted as input by the Workbench. To use the suggestion, return to the Workbench with the original proposal, revalidate against the current draft, and explicitly Apply. The portable review source has no write path or permission to alter a rack, project, recording or clipboard.

Linux supplemental evidence: compile the existing CLI target with C++20 (or directly using repository and core/dsp/include paths), then run:

    python3 tests/recommend/suggestion_review_saved_smoke.py /path/to/voxgleam-suggestion-review

The smoke checks actual redirected files, framing, prior neutral output, exact snapshot diffs, no-op, refusals, unchanged fixture files, and a non-importable result. An additional first-party JUCE acceptance file was passed unchanged as CLI baseline for the synthetic 75 → 97 case. macOS/Windows native execution remains separate.

## Tell stored changes apart from processing changes

Add `--format explain-v2` to either review command. For example, on the neutral baseline, changing compressor attack from 15 to 36 ms while its ratio remains 1:1 is a valid stored change; it does not change the processing settings. The same attack change **against a saved baseline with the compressor engaged** can change the processing settings. This check also handles zero-gain EQ bands and de-essing with zero maximum reduction.

Version 2 retains the exact numerical diff and adds a `processing` object:

- `comparison: settings_only`: only inactive controls changed. Keep the original suggestion as a draft if that was intended; no need to apply it expecting a sound change against this baseline.
- `comparison: effective_settings_changed`: the DSP would use different settings than the selected baseline. A quiet or unsuitable excerpt can still sound the same.
- `comparison: unchanged` or `not_evaluated`: no numerical change or validation refused, respectively.

All report `audibilityTested: false`. This compares the DSP settings that would be used under the same initial conditions, not sound on a specific WAV, a live project, or an original-versus-draft A/B result. It does not open any audio. The default report, `explain-v1`, and `--verify-saved-tone-stdin` retain their existing contracts. Version 2 is still not importable or applicable.

When a paired review rejects its saved baseline, v2 keeps the `invalid_saved_tone_baseline` code but also explains why if the first object could be delimited. For example, omitting `comp.attackMs` names that missing parameter (without inventing a line or range); an out-of-range ratio gives its allowed bounds and its line in the baseline, not in the second proposal. Unknown field names and rejected values are never echoed. If the baseline's boundary cannot be identified, the message stays generic. The proposal is not reviewed until the baseline is valid.

## Concentrated verification after testing resumes
Use the existing optional CMake target voxgleam-suggestion-review (enable VOXGLEAM_BUILD_LOCAL_REVIEW_TOOLS). It needs no JUCE/audio device beyond the header-only parameter validator. Combine native checks with the next Windows/macOS batch.

1. Use locally written synthetic text fixtures only. Confirm a valid saved file redirected as stdin produces deterministic numeric diff; a valid no-op returns an empty list. Pipe the identical bytes, point to a terminal or device, omit the request flag, add an unexpected argument, or use --help while stdin is a delayed pipe: pipe/terminal/device/extra/missing cases fail or return static help without mistaking terminal input for a saved file.
2. Fixtures: 4096 bytes allowed if valid, 4097 rejected; empty, whitespace-only, duplicate, forbidden output gain/path/command field, additional root property, unsupported schema, out-of-bounds, nonfinite/ambiguous numeric spellings, embedded NUL and early EOF fail closed. Include plain text and one isolated JSON fence with CRLF, especially Windows byte handling. Inspect stable file race/mtime behavior where deterministic.
3. Confirm neither valid completion nor errors write any file or echo original text/path/arguments. Compare unchanged source/prior project bytes. Parse stdout with strict JSON; verify fixed baseline, applied false/projectBound false, stable field order and only fixed fields. Feed the report back through Workbench Review and ensure it is rejected as a suggestion. Check stdout write failure is non-success; no audio, network, subprocess, clipboard or app endpoints should be opened.
