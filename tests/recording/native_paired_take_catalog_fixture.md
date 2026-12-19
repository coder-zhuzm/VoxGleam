# Native app-private paired catalog storage

Run on Linux from the repository root:

    tmp=$(mktemp -d)
    c++ -std=c++20 -Wall -Wextra -Wpedantic -Werror -O2 -I. -Icore/dsp/include tests/recording/native_paired_take_catalog_fixture.cpp -o "$tmp/catalog"
    mkdir -m 700 "$tmp/store"
    "$tmp/catalog" publish "$tmp/store"
    "$tmp/catalog" reopen "$tmp/store"

To inject file/directory EIO and EINTR, add
-DVG_TEST_WRAP_DIRSYNC -Wl,--wrap=fsync and use a fresh empty directory.
The writer sees real positive partial kernel writes and an exclusive publish
race between processes. Restart begins with a new process and new descriptors.

The production storage owner supplies the independently trusted, already
authorized directory FD. Never use the chosen take group or a receipt-supplied
location. Call Store::insertNew on the sealed publisher path and Store::find
only from the trusted post-choice lookup. Keep Gate's fresh native audio and
scope checks. This backend introduces no default, media authority, or Windows
implementation. Arbitrary same-user modification of private app storage is
outside scope.

File content is synced before exclusive rename; parent metadata is synced
before returning stored. After a visible but unconfirmed rename, never remove
or overwrite the final leaf. Exact read-only lookup does not adopt a visible
row until directory fsync succeeds. These are OS sync receipts, not a hardware
power-loss guarantee. Crashes before rename can leave ignored hidden staging
files; the backend does not enumerate or adopt them.

For the unverified Apple Silicon path, build with the intended macOS SDK and
exercise the actual private local APFS: no dataless hydration, 0700 directory
and 0600 single-link rows with no extended ACL, RENAME_EXCL collision
preservation, and supported directory fsync. Run the same native fixture after
separate process restart. GNU link wrapping is Linux only; reviewed Darwin
fault injection is separate. If directory sync is unsupported, remain off.
