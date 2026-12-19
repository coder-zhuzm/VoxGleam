# Windows Workbench paired-recording handoff and receipt

Independent, disabled-by-default presentation owner. It does not mount
another device picker, open a microphone or ask Windows for permission.
The existing Workbench permission check is diagnostic only, and the
separate reviewed RAW host does not yet own paired publication receipts.
This candidate gives the paired Workbench a safe final Record and status
contract rather than treating a generic recorder error as "not saved".

After app-scoped permission and exact format/folder review, the host may
offer that immutable view to its Record control. A direct release consumes
the offered object once. Before submitting, a worker must independently
re-read the awaited permission on the retained capability for the exact
application, user, window, view and current policy and revalidate the same
input, chosen channel, format, folder owner and file identity. Only the
same explicit folder creation scope and final leaf may continue; no
ambient default device, path lookup, or automatic retry. Each new review
uses an increasing view epoch; Old -> New -> Old cannot revive a click.
On retirement, the port must directly revoke the exact original owner.
The presenter does not wait synchronously for the writer.

Only an exact, terminal downstream receipt may move the display to one of:

- **Published:** the original atomic pair publication and raw/wet readback
  were verified, with a positive frame count.
- **Verified no publication:** no request was admitted, the exact worker
  positively stopped before rename, or a documented final result proves no
  rename. Missing files or a generic failure are not such proof.
- **Unknown:** the write may have been admitted, or receipt/readback is
  uncertain. It stays latched to the same attempt; no new Record is armed.
  The display tells the user to verify the original destination read-only,
  never to repeat Save. Once there is matching evidence that rename was
  admitted, no later negative report can resolve it. Only terminal verified
  readback of the same pair can do so. Generic submission/delivery uncertainty
  without admission evidence may also resolve by exact affirmative no-rename
  proof.

The existing NTFS writer returns the same `publishFailed` for some
pre-rename problems and for post-commit verification failure. It cannot
drive the precise negative or confirmed positive status by that value
alone. A future native host must obtain the exact rename/positive release
and paired-readback evidence before mounting this route. In particular,
a synthetic adapter, a successful AppCapability diagnostic, and the
reviewed selector do not establish a native same-application Win10/11
permission or driver Stop/drain. Already admitted kernel operations still
cannot be recalled. There is no product caller or real WinRT binding here.

Portable C++20 fixture:

    c++ -std=c++20 -Wall -Wextra -Wpedantic -Werror -O2 -pthread -I. -Icore/dsp/include tests/desktop/win_reviewed_pair_presenter_fixture.cpp -o <isolated-output>
    <isolated-output>

Only injected fakes are exercised, on any platform. No audio, real app
permissions, paths or private recordings are read or modified by this test.
