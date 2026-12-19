# Disabled-by-default Mac linked-catalog recorder handoff

This work does not activate a capture target, turn on a build setting, or
mount a UI. The new optional compile-time
VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION path takes a trusted explicit
LinkedCatalogProvider only when the existing reviewed Record request reaches
the Mac backend. With no provider the default two-track/ordinary capture
route is unchanged. A configured provider that refuses an intent is not
bypassed with a legacy fallback.

- mac_capture_bridge.mm: on explicit open, ask only the authorized
  project owner for fresh same-intent Context (project, new take, independently
  measured APFS UUID, catalog and revocable authority).
- mac_raw_input.mm: after reserve, bind exact Writer and lease. Independently
  remeasure ATTR_VOL_UUID from the already reviewed parent FD. After positive
  AU/HAL/consumer drain and native raw Take close, pass a one-use Closed
  handoff instead of immediately writing the registry. Ordinary bounded
  review continues independently.
- mac_capture_bridge.hpp: only a saved workflow with the exact same receipt,
  transport, input and current TCC check may consume that handoff. Recheck
  project plus current owner before entering registry insert, including
  after syncing the paired writer's parent. A failed enrollment never deletes
  valid saved audio. No legacy scan, auto-provision, or automatic relink.

To run the synthetic fixture (no OS capture or permission requests):

    tmp=$(mktemp -d)
    c++ -std=c++20 -O2 -Wall -Wextra -Wpedantic -Werror -I. -Icore/dsp/include \
      -DVOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE=1 \
      -DVOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION=1 \
      tests/recording/mac_linked_catalog_capture_fixture.cpp -o "$tmp/capture"
    mkdir -m 700 "$tmp/synthetic"
    "$tmp/capture" "$tmp/synthetic"

Also compile/run the synthetic combination with
-DVOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE=1. The fixture uses portable
Bridge, real offline serializer/Writer and private catalog/reader with a
provided synthetic volume value. For Apple CI, compile the native Mac
Objective-C++ files once with this candidate gate and AppleClang without
launching the app or native device path. The separate APFS Darwin fixture
is the native volume/birth proof; the synthetic capture tests do not prove
actual hardware stop, microphone privacy behavior or app integration.
