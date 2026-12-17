# Static MP3 helper signature preflight (development-only)

Run on macOS: `xcrun clang++ -std=c++20 -Wall -Wextra -Wpedantic -Werror -I. tests/desktop/mac_mp3_helper_preflight_test.cpp -framework Security -framework CoreFoundation -o /tmp/vg-helper-preflight && /tmp/vg-helper-preflight`.

This refuses a missing or unsigned helper, path traversal/symlinks, and malformed caller expectations. A real match requires the exact configured Developer ID Application team and signing identifier; there is no positive production signature, actual wrong-signed identifier, or launch in this fixture. Static validity is not notarization, app sealing, or authentication of the running process. Before any real launch integration, verify the final app and nested helper as a signed bundle and authenticate the running peer before passing audio. Any missing or ambiguous identity leaves MP3 disabled.

Apple references: [Static Code Check](https://developer.apple.com/documentation/security/secstaticcodecheckvalidity(_:_:_:)) and [TN2206](https://developer.apple.com/library/archive/technotes/tn2206/_index.html).
