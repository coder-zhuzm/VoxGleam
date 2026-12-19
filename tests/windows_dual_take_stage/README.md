# Windows development-only account-private paired output

This **default-off development candidate has no chooser, packaged build, Windows microphone permission, device or automatic creation caller**. The same native-only CTest target now consumes the actual Windows implementation of the existing shared `PrintedTakeSink`, using exactly one synthetic source interval in two output WAVs. Setup touches only new named directories in a disposable native test root and never changes a real folder or Windows policy.

- One existing plain local fixed-NTFS parent is held using the rooted read identity chain. The real parent DACL must have the exact protected current-owner-only test shape. Extra principals (including a contrast with `FILE_DELETE_CHILD`), unknown or inherited scope are refused; no fallback/default location. This does not promote an earlier UI ACL observation into a grant.
- A separate explicitly issued short-lived, one-use development intent is tied to the owner thread, same directory object and selection generation. The Windows access check obtains an anchored `FILE_ADD_SUBDIRECTORY` lease; identity and DACL are independently rechecked on the live opened object. An expired, revoked, mismatched or replayed ticket creates nothing. Once admitted the writer retains this scope for that pair only, without exposing a writable handle.
- Create the new staging directory and two files with explicit protected non-inherited account-owner ACLs. Preserve exact file IDs, verify size/header and check that both files have been flushed and closed. The only commit is one native same-parent, no-replace **directory** rename (the verified 82e21e0 scheme), admitting only the two expected files. No individual publish or copy fallback. On abort remove only owned identities; unrelated entries are retained.
- The trust boundary is **account-private**, not process-exclusive: code running with the same account/admin privileges, pre-existing privileged handles, policy and ACL changes after a recheck, power loss, or other filesystems are not isolated or certified. This does not authorize product creation or actual audio. A real UI write action, appropriate app/OS authorization, exact input identity, and positive Stop/callback drain remain separate. The fixture has no device at any point.

See Microsoft's [security-descriptor query and race caveat](https://learn.microsoft.com/en-us/windows/win32/api/aclapi/nf-aclapi-getsecurityinfo), [directory create and access rights](https://learn.microsoft.com/en-us/windows/win32/api/winternl/nf-winternl-ntcreatefile), [FILE_DELETE_CHILD](https://learn.microsoft.com/en-us/windows/win32/fileio/file-access-rights-constants), and [same-directory no-replace rename/close-descendants requirements](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/ntifs/ns-ntifs-_file_rename_information).

```powershell
cmake -S tests/windows_dual_take_stage -B proof -A x64
cmake --build proof --config Release
ctest --test-dir proof -C Release -V --no-tests=error
```
