# Real shared Mac process-output slot (unmounted)

The existing Analysis lease and sealed-Pair callback lease keep their private
claim/release API. Both reserve the same process-local holder as the optional
Timeline bridge. Legacy owners retain their original shared sentinel; Timeline
uses a nonreused holder ID, and only an exact-ID compare/release may relinquish
it. A separate ID sequence does not represent occupancy or a separate slot.

## Downstream Workspace bind

Construct a `timeline_mac_output_slot::Bridge` for the actual reviewed,
exclusive output-only Workbench graph/visit. Pass a fresh, serialized
`Current(Reviewed, Cookie)` check that verifies the actual current graph
and output review together with the exact pending stereo route callback;
do not authorize from an idle flag, default device, UI row number, or a copy
of the requested object. The guard must be non-audio and cannot reenter the
serialized output owner. Pass `Bridge::acquire()` to `CoreAudioOutput` as
its `ProcessPermit` provider, then use that object's exact `begin` and
`drain` in the existing stereo route ports.

The new permit ties the process-global claim to the exact reviewed output,
graph/visit and actual shared callback ownership (not just raw address).
Independent output or graph stop, exact cookie revocation, and Bridge
retirement revoke its lifetime immediately; none releases occupancy.
The callback/native owner retains the permit until positive stop, full ABI
callback quiescence, observer removal, detach and disposal. Cold refusal
before any SDK creation may release as no-route. Do not hold extra production
copies past successful teardown or destroy a quarantined unit to reopen.
On Back/close, revoke this Bridge or its exact cookie before publishing a
replacement view or output, then obtain positive serialized close.
The graph capability remains necessary for exclusion with recording/live rack;
the process slot itself only covers the three output claimants.

No existing product profile mounts this Bridge, and no real device,
audio API, catalog query, or hardware stream is used by the fixture.

## Synthetic check

```sh
c++ -std=c++20 -O2 -Wall -Wextra -Werror -pthread -I. -Icore/dsp/include \
  tests/desktop/timeline_mac_output_slot_bridge_fixture.cpp -o /tmp/vg-mac-process-slot
/tmp/vg-mac-process-slot
```

The test uses the existing Analysis lease and sealed-Pair output owner, plus
the actual Timeline owner/route/native lifecycle with a fake SDK. Every owner
excludes the others. Refused graph or opposite ownership does not start a new
route, a quarantined native close retains occupancy even after authority is
revoked, and only positive close hands the one slot to the next owner.
Stale cookie/graph scopes cannot revoke or release a replacement permit.
