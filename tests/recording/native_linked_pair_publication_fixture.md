# Linked pair writer, isolated no-device fixture

The product's default writer still emits exactly raw.wav and wet.wav. Only
a separate compile-time VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION build
with an explicit, independently authorized LinkPlan can stage pair.receipt.
No config enables that build, no real capture opens, and the Windows
frame-only pair-sink callback remains the default virtual implementation.

From the repository root, compile/run both versions on a private local volume:

    out=$(mktemp -d)
    c++ -std=c++20 -O2 -Wall -Wextra -Wpedantic -Werror -I. -Icore/dsp/include \
      tests/recording/native_linked_pair_publication_fixture.cpp -o "$out/default"
    "$out/default" "$(mktemp -d)"
    c++ -std=c++20 -O2 -Wall -Wextra -Wpedantic -Werror -I. -Icore/dsp/include \
      -DVOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION=1 \
      tests/recording/native_linked_pair_publication_fixture.cpp -o "$out/linked"
    "$out/linked" "$(mktemp -d)"

On Linux add -DVG_TEST_FAIL_RECEIPT_IO -Wl,--wrap=write,--wrap=fsync to the
linked fixture for actual positive partial sidecar write followed by EIO,
stage-directory sync error before publication, and capture-parent sync error
before enrollment. The synthetic source is injected directly into raw::Take,
not a real driver. APFS support and real stable volume UUID should be verified
with the separate Darwin same-FD fixture before product mounting.

Future wiring: let the trusted capture owner allocate persistent project/take
IDs and obtain the actual same-FD native volume UUID independently. After
reserve and before startPrinted, arm the exact Writer with that exact lease
and the app-private catalog, never the user's media directory. The serializer
supplies the true first packet stamp, not a guessed timeline zero. Reuse the
existing exclusive group rename to publish both fully sealed WAVs and the
sidecar together. Sync and verify that exact group before catalog enrollment.

After the actual positive close/drain result, call registerLinked once before
takeEvidence consumes publishedFrames_. A failed enrollment does not delete
or invalidate the already saved audio, but no linked authorization follows
from a sibling receipt alone. Never retry from a legacy group or reload a path
as authority. If the independent Store reports a visible but unconfirmed write,
follow that Store's no-clobber and subsequent exact-observation policy.
