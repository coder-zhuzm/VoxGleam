# Windows RAW file staging (native fixture only)

This default-off file primitive is not a folder picker, a recording sink, or a desktop route. Supply a live handle for an already explicitly approved private take directory. The implementation duplicates the handle and checks for a plain directory on a positively identified Mount Manager fixed NTFS volume. Unknown classifications and network shares are not accepted. The Mount Manager name is used only for classification, not to reopen or modify any path. A caller still needs an independently verified destination grant and the existing stop/drain/permission gates. This candidate does not install a Windows RAW writer or publish a take directory.

The generated staging sibling uses one component, an OS random name, and create-new relative to the held directory. The stage is never advertised as `raw.wav` before a flush and a no-replace rename by handle in the same directory. Uses only the NT rename operation; the Win32 rename wrapper was not used as a fallback. There is no pathname fallback, copying, replacement, or cleanup by pathname. A failing cleanup can leave a staged file; do not interpret the file as a healthy take. This is not a power-failure durability claim, a recovery mechanism, a private-folder ACL classifier, or a Win10/11 desktop compatibility claim.

```powershell
cmake -S tests/windows_raw_stage -B build-raw-stage -A x64
cmake --build build-raw-stage --config Release
ctest --test-dir build-raw-stage -C Release --output-on-failure
```

Microsoft contracts: [NtCreateFile and RootDirectory](https://learn.microsoft.com/en-us/windows/win32/api/winternl/nf-winternl-ntcreatefile), [OBJECT_ATTRIBUTES](https://learn.microsoft.com/en-us/windows/win32/api/ntdef/ns-ntdef-_object_attributes), [volume-name classification](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-getfinalpathnamebyhandlew), [SetFileInformationByHandle](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-setfileinformationbyhandle), [NtSetInformationFile](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/ntifs/nf-ntifs-ntsetinformationfile) and [FILE_RENAME_INFORMATION](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/ntifs/ns-ntifs-_file_rename_information), [FileDispositionInfo](https://learn.microsoft.com/en-us/windows/win32/api/winbase/ns-winbase-file_disposition_info).

The fixture prints whether the OS actually moved the ancestor or held directory. If both moves are vetoed by the OS, that run only demonstrates the veto and separation, not rename-away behavior.
