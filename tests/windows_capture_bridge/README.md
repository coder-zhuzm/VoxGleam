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
