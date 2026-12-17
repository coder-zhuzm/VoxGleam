# Mac native-rate input verification candidate

This does not make a headset recordable in an app. It does not open, create,
configure or start a unit, record samples, request permission or write files.
Only an explicit isolated SDK build enables its read-only adapter. The existing
44.1/48 kHz recording, picker and WAV format are unchanged.

- `report(object, uid)` re-resolves the explicitly selected opaque UID, reads
  one live physical input stream, the input data-source code (if offered),
  clock domain (if offered), period, nominal rate and both device ASBDs. An
  advertised property whose read fails is not treated as an absent property.
- `read(selection, alreadyOwnedAU)` independently checks the Apple AUHAL,
  bound endpoint, input enabled/output disabled, bus 1 device/client ASBDs,
  exact channel map, and actual HAL clock; double reads reject unstable
  snapshots. No default route, format setter, sample-rate conversion or
  hardware clock/source change is used. The PCM client representation may
  differ from the device representation without a rate change.
- The `Monitor` demands an exact 8/16/24/32 kHz across all negotiated formats,
  and requires the measured HAL rate and 250 ms callback host/sample-frame
  windows to agree within a provisional 1000 ppm. Integer frames must remain
  contiguous and host time monotonic. Invalid or unreadable state, delivered
  device/format/mode notification or discontinuity sticky-aborts that epoch,
  even if the configuration returns. No callback event opens a new input.
- Window receipts are provisional only: `verifiedThrough` excludes the
  current block until a later valid timestamp covers it. A static reading,
  nominal 48 kHz label, or these windows are not evidence of Bluetooth codec,
  acoustic bandwidth, a raw take written or a fully drained transport.

A future native capture owner must independently obtain explicit mic consent,
exact user selection and a real exclusive input lease, create only an
input-enabled and output-disabled AUHAL, bind real route/AU change listeners
before relying on the rechecks, and retain those watchers through stop,
detachment and positive callback/event drain. A watcher or owner loss must
revoke the candidate (including already buffered blocks); require exact route
and destination recheck at publication. Absence of a trustworthy measured
clock or channel map remains unsupported instead of silently falling back.
Drivers that only provide usable actual-clock testimony after an authorized
preroll require a separate owner design; this candidate cannot start such a
preroll. Any eventual output is a separate native-rate file; this does not
restore bandwidth or claim the headset's underlying codec. Final capture
and stop/drain, permission and real device compatibility are unverified.

Synthetic test:
```sh
c++ -std=c++20 -Wall -Wextra -Wpedantic -Werror -I. tests/mac_native_rate_input/fixture.cpp -o /tmp/vg-native-clock
/tmp/vg-native-clock
```
On an arm64 runner with macOS 27 SDK, run
`bash tests/mac_native_rate_input/check-native.sh`. The script links the
Apple getter-only adapter, checks its imports and does not load it.

Primary platform references: [AUHAL capture scope and channel map](https://developer.apple.com/library/archive/technotes/tn2091/),
[HAL measured clock](https://developer.apple.com/documentation/coreaudio/audiohardwaredevice/actualsamplerate),
[physical device stream](https://developer.apple.com/documentation/coreaudio/audiohardwarestream/physicalformat),
[host timestamp timebase](https://developer.apple.com/documentation/coreaudiotypes/audiotimestamp/mhosttime).
