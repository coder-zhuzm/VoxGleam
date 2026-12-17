# D5: desktop scan trust boundary

This is a local engineering note, not a claim that the released desktop scans or
loads other vendors' plug-ins.

| Surface | Verified source-level guarantees | Missing for the desktop |
| --- | --- | --- |
| Windows stopped first-party fixture | A native x64 MSVC test locks the exact fixed-drive, non-reparse roster under its build root. BCrypt measures the sole VST3 binary and worker. File handles are held across use; an exact child process in a Job Object returns success only for the expected first-party effect UID. | The fixture takes no selectable module or scan-ticket argument and returns process status, not catalog rows. The optional generic scanner is a different executable, not packaged or bound to a release receipt. |
| Apple Silicon stopped first-party fixture | The fixed build-owned helper and allowlisted bundle members are measured. The worker checks the exact bundle before and after its factory query, writes one expected class with a bounded ticket, and uses a local private response directory. | It trusts a private build tree. The generic worker target is not enabled on Mac; the desktop package has no embedded worker, identity contract, or Developer ID/notarization for this workflow. |
| Desktop candidate staging | Release staging inventories only the enumerated desktop/CLI payload and dependencies. | Neither stage includes the scanner. Packaging checks are not runtime signing, publisher validation, or native/scanner compatibility. |

Sources: [Windows fixed bundle](../../tests/own_win_vst3_host/build_guard.hpp),
[Windows worker](../../tests/own_win_vst3_host/factory_child.hpp),
[Mac build roster](../../tests/own_mac_vst3_host/receipt.py),
[Mac worker](../../tests/own_mac_vst3_host/factory_only.mm),
[Windows staging](../../scripts/release/stage_windows.py),
[macOS preflight](../../scripts/release/preflight.py).

## Read-only module identity

[Selection::verify](../../core/rack/vst3_file_identity.hpp) checks **one explicit
absolute selection** named VoxGleam.vst3 against an independently trusted build's
strict roster for the first-party target. It opens only expected regular files
for reads, checks byte counts and SHA-256, and refuses other entries or links.
The limited Mac layout verifies each listed auxiliary file as well as the
binary. Windows fixed-drive/non-reparse and Mac local-volume checks are
native-specific; a Linux fixture exercises the two layouts, not those policies.
Do not pass a roster read from the package itself, import this output as an
approval, or call this on the audio or UI thread. This snapshot neither pins
all paths nor proves publisher/signature trust. It is not a security sandbox
or a remedy for a hostile same-user file replacement race.

### Future integration, still disabled

- On a human-initiated selection, compare the selected build to the trusted
  roster. Keep the full selection and require explicit approval **before**
  running even the metadata child (module initializers can execute).
- Release and bind an app-owned worker independently: exact path, platform,
  build identity, size/SHA-256, signed distribution, appropriate native lookup
  policy, and private child-reply root. The child needs its own exact module
  check before enumeration. No discovery, folder crawl, or third-party load.
- Repeat full selection verification around the separately trusted query.
  The catalog handoff binds the original absolute module path, both matching
  **binary** digests, requested scan ticket, result ticket and bounded classes,
  plus the desktop catalog generation. Refuse if either full roster no longer
  matches the reviewed selection. A file identity result cannot produce a
  worker ticket or authenticate a reply.
- Even then, keep scene configuration permission separate from any ability to
  instantiate a plug-in. Third-party layouts, code signing policy and native
  execution validation are separate explicit scope.

## Synthetic verification

    g++ -std=c++20 -O2 -I. -Wall -Wextra -Wpedantic -Werror \
      tests/rack/vst3_file_identity_test.cpp -o /tmp/vg-file-identity
    /tmp/vg-file-identity

The fixture writes inert text under the expected names. It never runs a worker
or opens a plug-in using a loader.
