# Windows pinned-directory ACL evidence, not a grant

Standalone, native Windows fixture using only newly created disposable local fixed-NTFS directories. The observer borrows one live non-inheritable directory handle with READ_CONTROL and attribute/synchronization rights. It checks the expected volume and 128-bit File ID before and after the call. The observer never opens a pathname, obtains privileges, changes a security descriptor or returns a handle, write result or grant.

Positive is only the exact synthetic protected owner-only test shape: expected owner and one explicit, unflagged, file-full-access allow ACE solely for that SID. This is not effective-access evaluation. Contrasts include a separate read-allowed SID, a truly inherited ACE, another legal mask (unsupported), absent READ_CONTROL, mismatched ID, an inheritable handle, and a real reparse object. If symlink creation is unavailable that contrast is reported as skipped.

Microsoft documents [GetSecurityInfo](https://learn.microsoft.com/en-us/windows/win32/api/aclapi/nf-aclapi-getsecurityinfo) as a copy requiring READ_CONTROL and without race handling. [Security descriptor control](https://learn.microsoft.com/en-us/windows/win32/secauthz/security-descriptor-control) and [volume/File ID identity](https://learn.microsoft.com/en-us/windows/win32/api/winbase/ns-winbase-file_id_info) only describe the observed object and descriptor. This does not establish exclusion of same-account concurrent writers, pre-existing handles, privileged principals, or later descriptor changes. Product chooser identity, ACL/current-object recheck, and an explicit same-directory FILE_ADD_SUBDIRECTORY lease remain separate. Microphone permission and exact drain are independent.

```powershell
cmake -S tests/windows_pinned_acl_evidence -B build-vg-pinned-acl -A x64
cmake --build build-vg-pinned-acl --config Release
ctest --test-dir build-vg-pinned-acl -C Release -V --no-tests=error
```
