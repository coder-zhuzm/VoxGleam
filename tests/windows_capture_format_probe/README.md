# Windows format proof, optional and pre-Initialize

The portable fixture only injects a known client, permission relay and native-format data. It exercises the default-off feature, exact selected interface, stable client lease generation and app review revision, revoked/mismatched policy and cancellation, and a separate one-use Record gesture with an explicit channel. No audio samples are read.

```sh
c++ -std=c++20 -Wall -Wextra -Werror -pthread -I. tests/windows_capture_format_probe/probe.cpp -o /tmp/vg-win-format-probe
/tmp/vg-win-format-probe
```

The optional Windows source calls **only GetMixFormat** on a freshly proved, already retained and uninitialized exact IAudioClient, on that client's known owner MTA thread. It reads back the binding before and after, frees the SDK-allocated format, and validates unconverted 44.1 or 48 kHz IEEE float32, block alignment, and a concrete channel mask/count. It does not initialize the apartment itself. The native fixture enters its own MTA and supplies a stack fake; no devices opened or OS privacy dialog.

```bat
cl /nologo /std:c++20 /EHsc /W4 /I. /DVOXGLEAM_ENABLE_WINDOWS_CAPTURE_FORMAT_PROBE=1 tests\windows_capture_format_probe\native_fake.cpp core\recording\windows_capture_format_probe_windows.cpp /link ole32.lib
native_fake.exe
```

## Real handoff remains deliberately unavailable

`windows_input_handoff::takeForExplicitStart` is the current one-use native seam. It requires the Record click and resolves/revokes the original GIT cookie, returning an opaque transport port (not a pre-Record retained IAudioClient). The new format proof doesn't bypass this seam, initiate a second activation or guess whether a pointer is agile. It may be consumed once for format data after a separate explicit Record press; that data cannot activate or transfer anything. A real implementation needs the activation owner to retain its *same* independently authorized client on its original native owner, expose its current scope/nonce and verify a controlled one-use continuation there. If that ownership cannot be proved, no native format or Record capability is available. Release or generation change withdraws the previous review; Windows' privacy UI or an HRESULT is not an authorization source.

Microsoft documentation: [GetMixFormat before Initialize, format allocation and shared-mode behavior](https://learn.microsoft.com/en-us/windows/win32/api/audioclient/nf-audioclient-iaudioclient-getmixformat), [CoGetApartmentType](https://learn.microsoft.com/en-us/windows/win32/api/combaseapi/nf-combaseapi-cogetapartmenttype), [exact activation](https://learn.microsoft.com/en-us/windows/win32/api/mmdeviceapi/nf-mmdeviceapi-activateaudiointerfaceasync).
