# Isolated Windows reviewed RAW composition

No desktop, chooser, microphone or publication route is enabled. This Windows native fixture uses an already existing, explicitly supplied dedicated directory under a disposable local test directory. It never creates a chosen take directory and does not substitute a selected parent for that directory. The fixture simulates the explicit choice and input grants. Receipt, exact identity, lease checks, the WAV bytes, and file operations are real.

The internal wrapper consumes a move-only empty-at-review receipt and exact same-owner AddFile lease. The file stage borrows that same handle privately; there is no duplicate or raw handle returned to the caller. Existing input Take still controls Stop, seal and exact drain. At final admission after Flush, the retained directory/epoch and input liveness are rechecked immediately before one no-replace rename. An already-admitted syscall is not recalled. After creating its own stage the writer needs the same reviewed directory, not another claim of emptiness. Unrelated late files are never removed and an existing raw.wav wins.

Cross-folder receipts and leases, changed epoch, superseded same-directory review, another thread, source/destination withdrawal, and a late name collision are tested. This is not a proof of the real chooser gesture or restricted-ACL policy, Windows app capability, capture devices, installation, or power-loss durability.

```powershell
cmake -S tests/windows_reviewed_raw_stage -B build-vg-reviewed-stage -A x64
cmake --build build-vg-reviewed-stage --config Release
ctest --test-dir build-vg-reviewed-stage -C Release --output-on-failure
```
