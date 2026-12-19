# Windows reviewed paired writer: fixture-only composition

The exact reviewed handoff can now use the existing NTFS paired writer without
separate grant logic in the packet fixture. Bind on the same dedicated worker
that will run it: the inputs are the current already-issued reviewed source,
the exact selected folder/leaf/view/epoch, one separately explicit **create**
press for that same scope, and the move-only, already pinned read-only
`Directory`. The existing owner-only local NTFS ACL checks and exclusive
same-parent rename are unchanged. The display-only folder review object, a
permission diagnostic, an old pathname and an unreviewed device do not
authorize either action. The supplied create press is consumed even if
binding fails and cannot be replayed; neither binding function requests OS
capture permission or inspects audio devices.

The selection owner must issue `Session::revoke()` at actual retirement
(folder change, Back, view change, policy loss) before installing a different
scope. A callback must retain its original session, never look up whichever
selection happens to be current. Revocation directly flips that session's
native `WindowsPairDevelopmentOwner` veto before it returns; no posting,
waiting for the writer, or choosing another scope. A second concurrent
revoker never returns based solely on the first caller's incomplete flag.
The paired capture worker still stops/releases/drains and abandons its own
staged files. An already admitted single synchronous kernel rename cannot
be recalled; the adapter does not reclassify or delete a published result.
Native WAVs do not persist an absolute source-frame stamp or mint a durable
pair registration.

Portable, injected only:

    g++ -std=c++20 -Wall -Wextra -Wpedantic -Werror -O2 -pthread -I. -Icore/dsp/include tests/recording/windows_reviewed_pair_writer_fixture.cpp -o <isolated-output>
    <isolated-output>

Native synthetic-only, from an x64 MSVC 2022 Developer prompt; use an existing
newly created empty path on the runner's local NTFS outside a product or
user-media checkout:

    cl /nologo /std:c++20 /permissive- /utf-8 /W4 /EHsc /DNOMINMAX /D_WIN32_WINNT=0x0A00 /DVOXGLEAM_ENABLE_WINDOWS_PRIVATE_PAIR_CANDIDATE=1 /I. /Icore/dsp/include tests/recording/windows_reviewed_pair_writer_fixture.cpp /Fo:<isolated-output>.obj /Fe:<isolated-output>.exe /link Advapi32.lib Bcrypt.lib
    <isolated-output>.exe <dedicated-empty-NTFS-path>

Only the Windows build writes data, and only under that fixture root. All
capture ports/cookies/permissions in this test are synthetic even on native
Windows. Nonfixture ports are rejected before any method. This code does not
mount a product feature, display a chooser or prove real device authorization,
Win10/11 same-target driver/Stop behavior, release signing, or a Mic grant.

## Writer witness

The same-worker `Session::writerReceipt()` observes its own native writer,
not a legacy `TakeStatus` and not a path. Binding the scope alone reports
no proof. The writer issues a definite no-rename result only before
kernel submission or on an explicit no-replace collision; its normal
cleanup is unchanged in those cases. A previously activated native
writer never resubmits. Any other ambiguous admitted result retains the
possibly committed output and has no verified frame count. After native
success, both sealed WAV identities, bounded exact headers/shapes, the
expected entry names, and their exact same final directory are rechecked
before positive receipt. This is not a full content digest or a proof
against another process with equivalent user privileges.

The standalone `tests/windows_dual_take_stage` target also injects
post-success readback loss under its existing test-only definition. Its
real local NTFS rename must leave both expected WAVs byte-identical even
after explicit cancellation and destruction; the receipt remains unknown,
and cannot be reused for another writer. No production enablement here.
The Workbench must combine the exact receipt with independent terminal
capture/worker evidence, never resolve an unobserved/unknown result from
generic failure or absence of a file.
