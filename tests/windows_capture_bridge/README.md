# Windows exact capture bridge: synthetic proof only

No native provider is constructed or installed. The default bridge is inert. The SDK-neutral fixture injects an exact WinRT-shaped catalog, verified format facts, policy evidence, one-use handoff and a capture-only port. It uses the actual broker, input transport and raw writer. No build launches the app or requests an OS permission. The fixture generates only synthetic samples.

```sh
c++ -pthread -std=c++20 -Wall -Wextra -Werror -I. tests/windows_capture_bridge/bridge.cpp -o /tmp/vg-win-capture-bridge
/tmp/vg-win-capture-bridge
```

`host_compile.cpp` is a compile-only template instantiation for a local build with JUCE headers. The production desktop, its UI and native SDK adapters are unchanged. `lastIssue()` can distinguish an unavailable catalog, missing exact shape and changed input for a future authorized host. A missing format is not a mono default.

## Native gap and next review

- The real WinRT selector proves an opaque capture-interface identity, not native format or privacy. Windows read-only privacy diagnostics, a successful HRESULT, registry values and existence of a microphone must **not** implement `PermissionSource`. Native preparation needs a separately verified, exact-attempt grant and revocation source with current policy revision. Windows 10/11 app identity and privacy behavior still need a real separately authorized acceptance matrix.
- After that grant, review a separate read-only format phase on the **same exact returned client** on its owner apartment, bound to its current offer/nonce. Microsoft documents `IAudioClient::GetMixFormat` before `Initialize`. Bind that result before the separate Record action; verify it again when starting. This candidate does not implement or run that phase. Do not open by an inferred MMDevice ID, guess a Bluetooth sample rate, or treat the endpoint format property as the engine mix format.
- While running, a denied/revised scoped grant or a stale selection revokes the transport and prevents a success receipt. A valid Stop requires a later real packet boundary and proven owner release. Unknown driver shutdown retains the original owner, writer and exclusive transport lease. This candidate does not assert atomic revocation of a physical device or an already committed file; after an owner has actually published, subsequent UI observations can suppress a receipt, not undo the file.

Primary SDK sources: [GetMixFormat](https://learn.microsoft.com/en-us/windows/win32/api/audioclient/nf-audioclient-iaudioclient-getmixformat), [ActivateAudioInterfaceAsync](https://learn.microsoft.com/en-us/windows/win32/api/mmdeviceapi/nf-mmdeviceapi-activateaudiointerfaceasync), [opaque endpoint IDs](https://learn.microsoft.com/en-us/windows/win32/coreaudio/endpoint-id-strings), [endpoint audio properties](https://learn.microsoft.com/en-us/windows/win32/coreaudio/audio-endpoint-properties).

## Optional retained review orchestration

The separate fixture review_bridge.cpp requires the exact-client review
loan. Compile and run it on its own on Windows, for example:

    cl /nologo /std:c++20 /EHsc /W4 /I. tests\windows_capture_bridge\review_bridge.cpp
    review_bridge.exe

It does not reference a Windows SDK device or permission API. The legacy fixture
and unmodified Host<Bridge> remain unchanged in behavior.

The unformatted picker provides only a scoped WinRT row (chooseExact).
Then authorize that row, explicitly call reviewFormat, display the
read-back verifiedFormat, explicitly confirmChannel, and press Start
as a distinct action. The worker that claims the review remains alive and
owns the one-use Record transfer; it never passes a COM reference to the UI.
view().version validates each gesture; the loan internally preserves the
original review-view epoch and nonce for the separate Start. Cancellation,
device change, permission/revision change or leave withdraws the proof; a
submitted loan must settle before the owner can be released.

The SDK provider must implement Worker::review and takeReviewed on the
same entered MTA, via the exact retained loan, and bind an exact native
pre-Initialize descriptor guard (bindReviewedMix) to the adopted port and
job Control. At inspect and immediately before prepare, preparedMix
must attest the exact cached capture descriptor, including channel mask.
The native guard must also verify the descriptor that is actually handed
to Initialize; a generic rate/channel result or a caller's expected mask
is not this proof. Missing/mismatching proof closes rather than starting.
The bridge does not create a production provider or mount a page. The
generic host's legacy picker contract needs separate future UI controls
for identity, optional format, explicit channel and Record. Windows API
format metadata and app privacy diagnostics still cannot supply the
independently trusted same-attempt permission/revocation lease.

## Reviewed JUCE host fixture

`apps/desktop/windows_reviewed_capture_host.hpp` provides an opt-in injectable host, not a desktop mount or SDK permission provider. It requires a real Bridge in retained-review mode, the dedicated asynchronous refresh ports, an explicit local directory chooser, and the existing exclusive Workbench lease. The application must keep the owner alive while `mayRelease()` is false. Missing or stale evidence does not bypass Bridge guards. The recorded fixture uses a synthetic exact client, consent, input and lease with an actual JUCE window and the actual Bridge/RAW writer. It makes no OS privacy/device claim.

```powershell
cmake -S tests/windows_capture_bridge/reviewed_host_fixture -B build-host -DVOXGLEAM_JUCE_SOURCE_DIR=c:/path/to/pinned-JUCE
cmake --build build-host --config Release
ctest --test-dir build-host -C Release --output-on-failure
```
