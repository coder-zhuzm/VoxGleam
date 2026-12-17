# D7 · Save an accepted offline draft as a standalone suggestion

Product interaction initially checked against [main 477bd50c](https://github.com/coder-zhuzm/VoxGleam/commit/477bd50c480f272586c8bb46c3900161670c90dd). Existing manual review, draft confirmation/undo and equal-loudness A/B WAV generation remain unchanged. A/B files do not constitute a preference or an approval to save a scene.

## User flow

In Analysis → Offline suggestions, after confirming a validated suggestion into the offline draft, the visible draft diff offers **另存参数** (Save parameters). The person can use it after comparing the existing local A/B files. The app does not claim the files were listened to and does not require or start a playback device. Choose a new `.json` name in the in-app chooser, or cancel/close to keep nothing new. An unconfirmed preview cannot be saved.

The new standalone file contains the 13 current, validated suggestion parameters in existing v1 JSON, including the exact values accumulated in the applied draft. It deliberately omits output gain, source/audio, file and project references, provenance, original paste text, A/B artifacts and any automatic Apply flag. The same panel can validate text pasted manually from that file later, still without applying it. This is a portable offline draft, **not** a rack scene, a `.vgproject`, an executable DAW preset or an exported A/B selection.

## Boundaries

- Opening the chooser is not an approval to overwrite. Cancel, hidden/retired pane, stale request, changed selection/owner/source revision, different applied ticket/draft revision, or non-stopped/unknown capture and stream state cannot publish. The existing explicit source guard is rechecked on confirmation and immediately prior to publishing.
- Existing parent directories may be chosen by the person, but relative paths, non-JSON filename, alternate data-stream aliases and UNC/device prefixes are rejected. The app makes no application-level network calls or claims about what the user's chosen storage volume may sync.
- A temporary complete JSON lives only in the existing same-parent private staging mechanism and is published with the existing atomic no-replace helper. Existing targets, including symlinks or a racing same-name creation, are never replaced. Undo/close only affect the existing transient draft and do not remove earlier explicitly saved JSON or A/B files. This increment reads no audio and adds no model/process/transport/auto-apply path.

## Verification

- Linux targeted C++20 core fixture (`tests/recommend/suggestion_snapshot_test.cpp`) passed with warnings-as-errors: blank and unconfirmed eligibility, exact reusable schema, source/A/B sentinels unchanged, cancel, stale before and after staging, successful UTF-8-name publication, no replacement or late collision, regular and dangling symlinks, no pending stage files, re-review without mutation, active transport via the existing guard and precision refusal.
- Linux native 520 px JUCE `tests/desktop/suggestion_save_native.cpp` passed in an isolated synthetic window using the checked production panel and in-app file chooser: Save initially disabled and disabled for staged-only preview; Space activated the control; canceled without writing; selected a real fixture directory/file through the chooser; confirmed JSON bytes; refused after a synthetic source-revision gate changed while chooser was open; Undo restored prior in-memory parameters without deleting saved JSON. The isolated authenticated display transport was localhost only; no real project, user voice, audio device, OS-native dialog, external service, or CI used.
- Rebased onto [main cfb4fd05](https://github.com/coder-zhuzm/VoxGleam/commit/cfb4fd057d70ccdfcf4f4df45cb9b7120cc94eb1) without changing the saved-draft code or native fixture. The headless CTest uses an exclusive synthetic temporary directory and removes only its own fixtures. The Linux Release CTest target passed three consecutive runs. Windows/macOS build/runtime and full desktop preview are not claimed by this evidence.

## Native batch hookup

- `BUILD_TESTING=ON` registers the normal headless test `vg_suggestion_snapshot`. Build with `cmake --build build --config Release --target vg_suggestion_snapshot`; run with `ctest --test-dir build -C Release -R "^vg_suggestion_snapshot$" --output-on-failure`. This test needs no JUCE, libebur128, device, voice recording, network service or manual file. It is quiet on success.
- With the existing pinned local JUCE checkout, `VOXGLEAM_BUILD_DESKTOP=ON` and `VOXGLEAM_BUILD_SUGGESTION_FIXTURE=ON` also make `VGSuggestionSaveFixture` available: `cmake --build build --config Release --target VGSuggestionSaveFixture`. It links GUI basics only; CURL/web browser are disabled. Build/link is the Windows/macOS headless matrix claim; the GUI executable is not registered with CTest and is never launched by configure/build. For a separate interactive desktop check, launch it only with an empty synthetic output directory; no change to the existing Linux native procedure.

## Invalid local Agent reply files

With **打开参数文件**, explicitly choose one regular local JSON file saved as UTF-8 without a BOM. A valid v1 reply still opens only a preview. A rejected value may show the known parameter, its allowed range, and the physical line; duplicate or disallowed keys may show the line without quoting the key. For general JSON syntax errors the message does not guess a location. A known field with a quoted value, scientific notation or more than six decimal places gets a v1 fixed-decimal hint. A pasted reply selects the known key; a file remains unopened and reports the safe line and field. A nonzero gain on an inactive EQ band needs 40–16000 Hz or zero gain. Zero frequency with zero gain stays valid. The last applied draft and pasted text remain intact, but any older pending Apply is disarmed. Diagnostics never display the original reply, rejected value, filename or path, and do not change the grammar, file bounds or file safety rules.

## Discard a preview without undoing an approved draft

After validating pasted JSON or opening a valid file, **放弃预览** drops just the pending proposal. The editor retains its text for correction and requires fresh validation before Apply. **撤回** is disabled during preview; it reverts an applied change, not a pending one. With no prior approval, discarding enables neither Save nor Copy. With a prior approval, its diff, Save, Copy, Undo and any still-current A/B receipt become available again, subject to the existing source and owner checks.

Linux checks use an isolated graphical session and synthetic data:

- `suggestion_xvfb_smoke.py` drives Tab/Space and a 520 px mouse target, then re-validates the retained text. Use an authenticated disposable Xvfb display without a maximising window manager for this coordinate-based test.
- `VGSuggestionSaveFixture` checks discard before and after approval, including file preview, editor focus, unchanged saved JSON and subsequent Undo. Its optional clipboard check is for disposable sessions only.
- `vg_draft_comparison_guard` (enable `VOXGLEAM_BUILD_DRAFT_COMPARISON_FIXTURE`) takes a synthetic WAV and an empty output directory. It renders the 75 Hz draft, discards a 100 Hz preview, re-validates identical text and rejects both copied and queued old actions. Only a new explicit Apply followed by Render produces a second pair. The first pair and its levels file stay byte-identical.

These checks do not launch a model, play audio, use a real microphone or certify Windows/macOS behavior.
