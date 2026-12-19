# Windows paired review / destination join (synthetic only)

A retained reviewed capture lease and a separate verified folder creation
action used to be individually testable, without one exact, scoped join.
The fixture adapter binds the actual broker-issued reviewed attempt, normalized
format, explicitly selected channel, independent/current policy revision and
a different creation gesture for one exact folder generation/ID/new final
leaf. Keeping the older "destination is current" boolean true while switching
the chosen folder does not transfer the authorized destination. A copied
review object is not the original owner snapshot.

The existing packet/printing/positive drain/serializer and paired stage
implementation remains unchanged. A fresh sticky revoke also reaches the
destination-owned publication veto. A real NTFS adapter must forward this to
the already-pinned exact WindowsPairDevelopmentOwner::revoke, never a
different writer/selection. The mock tests the relay while its writer is
at the final admission, not the kernel rename result. The existing one
synchronous admitted kernel rename cannot be recalled.

Portable proof, no Windows libraries or native devices needed:

    tmp=$(mktemp -d)
    c++ -std=c++20 -Wall -Wextra -Wpedantic -Werror -O2 -pthread -I. -Icore/dsp/include \
      tests/recording/windows_reviewed_pair_fixture_gate.cpp -o "$tmp/exact-pair"
    "$tmp/exact-pair"

Still synthetic-only, including on Windows: native 'opaque' ports are
rejected before any action. The fixture does not emulate a system grant,
discover or start hardware, loosen any consent gate, use an arbitrary path,
change normal build definitions, or claim native Win10/11 recording.
