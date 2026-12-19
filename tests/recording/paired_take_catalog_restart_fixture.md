# Offline paired-catalog restart contract

This fixture uses a private disposable Linux directory, known synthetic PCM24 WAVs,
and two process invocations. The writer and its in-memory objects exit before
the second invocation. Both participants use the real local file descriptors;
the verifier reads both synthetic lanes, checks exact header/pad/payload, and
uses Linux statx birth/volume/inode data for exact-object comparisons.
No device or real audio data is involved. An unavailable birth-time observation
fails the fixture rather than silently treating an inode as persistent proof.

From the repository root:

    tmp=$(mktemp -d)
    c++ -std=c++20 -O2 -I. -Icore/dsp/include tests/recording/paired_take_catalog_restart_fixture.cpp -o "$tmp/catalog"
    mkdir -m 700 "$tmp/synthetic"
    "$tmp/catalog" publish "$tmp/synthetic"
    "$tmp/catalog" reopen "$tmp/synthetic"

The test-only row backend is single-writer and has no product code path.
A production registry port must be independently provisioned under the
application's private storage, descriptor-pinned/no-link, hard-limited and
exact-read, and use a durable stage + exclusive commit before trusted lookup.
Rows from a user-supplied audio directory, imported projects or restored
folders are never trusted. Copying the sibling sidecar and byte-identical WAVs
is not enrollment. This does not promise protection from arbitrary same-user
modification of the application's private catalog; no signature is provided.

Product call sites, not wired by this change:

1. Native pair rollover: bind project/take IDs to one writer's authorized
   capture intent, and prepare the sidecar in its existing private staged
   group. The sidecar stores geometry and the exact ordered writer payload
   digests. The producer callback still does no filesystem work.
2. Mac recorder close/drain in core/recording/mac_raw_input.mm, after the
   paired writer's positive exclusive publication, verify the same native
   parent/group and sealed ordered RAW/Wet objects before calling
   paired_take_catalog::registerNew. Adapt the real durable app-private
   catalog store; never re-enroll from a sibling receipt. An incomplete
   registry transaction leaves the recorded pair usable outside linking, not
   an inferred linked candidate. Separate platform/native-ID proof required.
3. Future explicit choose operation in the Mac project host: pin only this
   group and the two read-only native handles; parse exactly the selected
   receipt by a bounded descriptor read. Call findAfterChoice on the
   independent trusted catalog. Hash both ordered PCM24 lanes from the held
   handles while checking live authorization and exact native names.
4. On the serialized host, reobserve current chooser/catalog and pair
   provenance and pass the worker proof to paired_take_receipt_gate::Gate.
   Only after approval may the host adopt a fresh, scoped runtime Binding
   for project_document / project_storage. No file opening on a remembered
   path, automatic lookup of other devices/files, or default feature change.
