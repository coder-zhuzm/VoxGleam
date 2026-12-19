# Darwin arm64 native APFS no-device proof

This Darwin-only fixture has two explicit invocations. Pass a canonical,
0700 test root on local writable APFS. The second invocation reopens only
known disposable synthetic inputs created by the first. A failed native
identity, no-hydration policy, or directory sync is a failed proof, never a
pass with run-time fallbacks.

    out=$(mktemp -d)
    xcrun -sdk macosx clang++ -std=c++20 -O2 -Wall -Wextra -Wpedantic -Werror \
      -I. -Icore/dsp/include tests/recording/native_paired_take_reader_darwin_fixture.cpp -o "$out/darwin-pair-proof"
    mkdir -m 700 "$out/synthetic"
    "$out/darwin-pair-proof" publish "$out/synthetic"
    "$out/darwin-pair-proof" reopen "$out/synthetic"

This fixture independently queries ATTR_VOL_UUID with fgetattrlist on the
exact FD, and compares fixed packed ATTR_CMN_CRTIME with fstat birth on all
held objects. See the [Apple XNU manual](https://github.com/apple-oss-distributions/xnu/blob/main/bsd/man/man2/getattrlist.2).
No cloud placeholder is created: testing the no-materialize thread policy
does not prove a real File Provider download scenario. Filesystem fsync
replies are not power-loss recovery. The reader, catalog and synthetic PCM
use no device APIs; this does not run VoxGleam or touch user media.
