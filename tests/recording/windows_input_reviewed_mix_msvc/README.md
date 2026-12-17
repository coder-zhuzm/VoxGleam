# Windows exact reviewed mix at Initialize

Opt in on the existing Windows transport only. A native owner invokes
`bindExpectedMix(*nativePort, reviewedDescriptor, jobControl)` before
calling `inspect()` or wrapping that port. False means close/retire; never
continue unbound as a workaround. The descriptor binds the reviewed rate,
channel count, channel mask, 32-bit float width and interleaved block
alignment to the exact authorized generation/catalog/incarnation. The
provided `Control` belongs to that take and must outlive the native port
(including quarantine). All access is on the already-entered MTA owner;
there is no new activation, settings query, device choice or permission source.

- `reviewedMixAfterInspect` returns the last normalized, scope-checked
  metadata before Prepare; it performs no audio-device call itself.
- Prepare gets a **fresh** descriptor from the same held client, verifies
  the full reviewed shape and owner state, and passes that exact buffer to
  Initialize. It never substitutes the old inspected buffer.
- `verifiedMixSnapshot` separates observed Inspect from the actual
  normalized descriptor submitted to a successful Initialize. Losing
  permission, cancelling, leaving the owner or closing suppresses it.
- The unbound transport retains its existing one-read Prepare behavior.
  No app or release configuration automatically binds the reviewed path.

The final check is not an atomic lock on Windows hardware. An endpoint can
change between GetMixFormat and Initialize (or after setup); the port
checks its scope/permission/cancellation immediately before and after
Initialize, handles native failure, and still relies on owner invalidation
and existing stop/drain behavior. Success does not prove stable driver
format for the rest of that session. The reviewed descriptor does not
authorize recording, speak for a security setting, or imply live sound.

## Windows SDK fake fixture

```powershell
cmake -S tests/recording/windows_input_reviewed_mix_msvc -B build/win-reviewed-mix -G "Visual Studio 17 2022" -A x64
cmake --build build/win-reviewed-mix --config Release
ctest --test-dir build/win-reviewed-mix -C Release --output-on-failure
```

The fixture initializes COM on MTA for the thread gate and uses stack fakes
for every audio interface. It does not enumerate, activate or open a real
endpoint, call a permission API, or record/play audio. It checks a mask-only
change, sample width and alignment, stale authorization, cancellation and
Stop during GetMixFormat, synthetic permission and topology loss, native
Initialize failure after a good descriptor, rejected cross-thread access,
the exact fresh buffer passed to Initialize, and the unchanged legacy path.

API contract: [GetMixFormat before Initialize](https://learn.microsoft.com/en-us/windows/win32/api/audioclient/nf-audioclient-iaudioclient-getmixformat)
and [Initialize accepts a device-format input descriptor](https://learn.microsoft.com/en-us/windows/win32/api/audioclient/nf-audioclient-iaudioclient-initialize).
