# Fixed-NTFS paired take, native proof only

This standalone fixture never enumerates or opens audio devices. It uses a newly created, disposable, exclusively test-owned root on a local fixed NTFS volume. It does not accept a pathname, expose an adapter to the recorder or grant any permission. The ordinary Windows client is unchanged.

A held plain parent yields one new child staging directory. Two synthetic PCM24 WAVs are opened by fixed leaf against that directory object and neither can overwrite a name. Both are flushed and closed, then cleanly rechecked by name and file identity. The fixture makes one same-directory no-replace rename of the **directory** to publish both leaves as a group. It never renames the two WAVs into the public namespace individually or falls back to copying. An unknown child, invalid root, already used stage, one failed write, withdrawn admission, or existing final name forbids publication. Abort deletes only owned entries by live identity; it will leave the stage in place when an unrelated child is present.

Microsoft documents [root-relative single-name create](https://learn.microsoft.com/en-us/windows/win32/api/winternl/nf-winternl-ntcreatefile) and [simple-leaf rename with a null RootDirectory](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/ntifs/ns-ntifs-_file_rename_information); close descendants before a directory rename. Symlink leaves are first opened as reparse objects and refused when the disposable test's Windows privileges support creating a symlink. A skipped symlink check is not evidence of native reparse behavior.

This proves only group visibility by one native rename on the tested runner, not directory durability through power loss, unrestricted NTFS/filesystem support, a real chooser/ACL, concurrency with untrusted writers, a production PrintedTakeSink, or permission/Stop/drain on the target Windows app. Native publication must remain off until a trusted owner proves the exact scope and supplies a positively drained take.

```powershell
cmake -S tests/windows_dual_take_stage -B build-vg-dual-stage -A x64
cmake --build build-vg-dual-stage --config Release
ctest --test-dir build-vg-dual-stage -C Release -V --no-tests=error
```
