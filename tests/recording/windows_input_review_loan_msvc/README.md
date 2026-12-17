# Windows exact capture format review loan

Default off. This is not an authorization source, desktop feature flag in the
release, or Windows recording claim. The desktop has no production permission
provider or call site here. A trusted permission source must independently
validate the exact selected capture authorization, topology and policy epoch.
AppCapability diagnostics, HRESULTs, a checkbox or a claimed device name do
not satisfy that contract.

For an approved private Win10/11 integration, explicitly use
`Broker(cookies, trustedPrivacy, true, ReviewMode::required)` and build with the
existing Windows input transport/handoff flags plus
`VOXGLEAM_ENABLE_WINDOWS_CAPTURE_FORMAT_PROBE=1` and
`VOXGLEAM_ENABLE_WINDOWS_CAPTURE_REVIEW_LOAN=1`. It uses the selector's exact
capture interface and the original activation callback's single GIT cookie.
The optional compile definitions do not mount anything. The old unreviewed
Start API cannot run on a review-required broker.

Call `reviewExactInputFormat` only after independent permission plus a named
user Review press (owner view epoch and monotonic gesture per authorization).
It obtains and releases an apartment-local reference to the already-retained
client, calls only the same client's pre-Initialize format reader, and returns
only a normalized format/token. It does not read audio or request permission.
No client pointer is held in the view or retained between Review and Record.
The Record button passes a **later** gesture, same live view and review token,
and the explicitly selected channel. On the same MTA worker,
`takeReviewedInputForStart` resolves the original GIT cookie again, checks the
full normalized layout (including channel mask), retires the GIT cookie and
hands the exact client to the existing input owner without initializing it.
The eventual recording owner still handles transport initialization and Stop.

The view owner must forward cancel, selection/view change, loss and permission
revision changes; never revive a revoked authorization. GIT retirement waits
until a cancelled read has returned its reference. A rejected Start stays
exclusive until its local reference is returned. Unknown retirement is
quarantined; no timeout, ambient reactivation or fallback can unlock it.
The new functions never enumerate endpoints, change Windows settings, call
`RequestAccessAsync`, or use default/render/loopback endpoints.

Microsoft documents both [pre-Initialize GetMixFormat](https://learn.microsoft.com/en-us/windows/win32/api/audioclient/nf-audioclient-iaudioclient-getmixformat)
and [the GIT caller-apartment and no concurrent revocation contract](https://learn.microsoft.com/en-us/windows/win32/api/objidl/nf-objidl-iglobalinterfacetable-getinterfacefromglobal).
This candidate targets Windows 10/11, not the separately documented Windows 8
initial COM thread caveat. No real OS, device or audio-driver timing, permission
policy or transport behavior was proven by the fake fixtures.

## Native build + deterministic fake test (no hardware)

```powershell
cmake -S tests/recording/windows_input_review_loan_msvc -B build/win-input-review -G "Visual Studio 17 2022" -A x64
cmake --build build/win-input-review --config Release
ctest --test-dir build/win-input-review -C Release --output-on-failure
```

The target compiles/links the native Windows SDK adapters and executes only
the portable fake cookie/format/permission fixture. The separate, already
reviewed native fake IAudioClient format reader fixture under
`tests/windows_capture_format_probe` supplies the ABI-side format proof.
Neither fixture uses a real Windows audio service or a security watcher.
